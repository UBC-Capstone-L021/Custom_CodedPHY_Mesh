#include "radio.h"

#include <errno.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/irq.h>
#include <zephyr/drivers/clock_control.h>
#include <zephyr/drivers/clock_control/nrf_clock_control.h>

#include <hal/nrf_radio.h>
#include <hal/nrf_power.h>
#include <nrf_erratas.h>

/* 2476 MHz: above Wi-Fi channel 11, not a BLE advertising channel. */
#define RADIO_CHANNEL 76
#define RADIO_TX_POWER NRF_RADIO_TXPOWER_POS8DBM

/* Our own network address, so we never decode ordinary BLE packets. */
#define RADIO_ADDR_BASE 0x00C5A3E7 /* low 3 bytes used */
#define RADIO_ADDR_PREFIX 0x9B

/* Same checksum polynomial as BLE (24 bit). */
#define RADIO_CRC_POLY 0x00065B
#define RADIO_CRC_INIT 0x555555

/* Longest packet is ~17 ms on air at 125 kbps. */
#define STATE_TIMEOUT_US 30000

/* Byte 0 is the length field, payload follows. */
static uint8_t tx_buf[1 + RADIO_MAX_PAYLOAD];
static uint8_t rx_buf[1 + RADIO_MAX_PAYLOAD];

static radio_rx_cb_t rx_cb;

static int hfxo_start(void)
{
	struct onoff_manager *mgr = z_nrf_clock_control_get_onoff(CLOCK_CONTROL_NRF_SUBSYS_HF);
	static struct onoff_client cli;
	int err;
	int res;

	if (!mgr)
	{
		return -ENODEV;
	}

	sys_notify_init_spinwait(&cli.notify);
	err = onoff_request(mgr, &cli);
	if (err < 0)
	{
		return err;
	}

	do
	{
		err = sys_notify_fetch_result(&cli.notify, &res);
		if (!err && res)
		{
			return -EIO;
		}
	} while (err);

#if NRF54L_ERRATA_20_PRESENT
	if (nrf54l_errata_20())
	{
		nrf_power_task_trigger(NRF_POWER, NRF_POWER_TASK_CONSTLAT);
	}
#endif

	return 0;
}

/* Stop whatever the radio is doing and wait until it is idle. */
static int radio_disable(void)
{
	nrf_radio_shorts_set(NRF_RADIO, 0);
	nrf_radio_int_disable(NRF_RADIO, ~0);
	nrf_radio_event_clear(NRF_RADIO, NRF_RADIO_EVENT_DISABLED);
	nrf_radio_task_trigger(NRF_RADIO, NRF_RADIO_TASK_DISABLE);

	for (int i = 0; i < STATE_TIMEOUT_US / 10; i++)
	{
		if (nrf_radio_event_check(NRF_RADIO, NRF_RADIO_EVENT_DISABLED))
		{
			nrf_radio_event_clear(NRF_RADIO, NRF_RADIO_EVENT_DISABLED);
			return 0;
		}
		k_busy_wait(10);
	}

	return -ETIMEDOUT;
}

static void radio_configure(void)
{
	nrf_radio_packet_conf_t conf;

	nrf_radio_mode_set(NRF_RADIO, NRF_RADIO_MODE_BLE_LR125KBIT);
	nrf_radio_fast_ramp_up_enable_set(NRF_RADIO, true);

	memset(&conf, 0, sizeof(conf));
	conf.lflen = 8;									  /* 1-byte length field */
	conf.plen = NRF_RADIO_PREAMBLE_LENGTH_LONG_RANGE; /* coded PHY preamble */
	conf.cilen = 2;									  /* coding indicator */
	conf.termlen = 3;								  /* coded PHY terminator */
	conf.maxlen = RADIO_MAX_PAYLOAD;
	conf.statlen = 0;
	conf.balen = 3; /* 3 base + 1 prefix */
	conf.big_endian = false;
	conf.whiteen = true;
	nrf_radio_packet_configure(NRF_RADIO, &conf);

	nrf_radio_crc_configure(NRF_RADIO, RADIO_CRCCNF_LEN_Three,
							NRF_RADIO_CRC_ADDR_SKIP, RADIO_CRC_POLY);
	nrf_radio_crcinit_set(NRF_RADIO, RADIO_CRC_INIT);

	nrf_radio_base0_set(NRF_RADIO, RADIO_ADDR_BASE);
	nrf_radio_prefix0_set(NRF_RADIO, RADIO_ADDR_PREFIX);
	nrf_radio_txaddress_set(NRF_RADIO, 0);
	nrf_radio_rxaddresses_set(NRF_RADIO, 1);

	nrf_radio_frequency_set(NRF_RADIO, 2400 + RADIO_CHANNEL);
	nrf_radio_txpower_set(NRF_RADIO, RADIO_TX_POWER);
}

/* Radio must be idle. Listens continuously; re-arms itself after each packet. */
static void rx_start(void)
{
	nrf_radio_packetptr_set(NRF_RADIO, rx_buf);
	nrf_radio_shorts_set(NRF_RADIO,
						 NRF_RADIO_SHORT_READY_START_MASK |
							 NRF_RADIO_SHORT_END_START_MASK |
							 NRF_RADIO_SHORT_ADDRESS_RSSISTART_MASK);
	nrf_radio_event_clear(NRF_RADIO, NRF_RADIO_EVENT_CRCOK);
	nrf_radio_int_enable(NRF_RADIO, NRF_RADIO_INT_CRCOK_MASK);
	nrf_radio_task_trigger(NRF_RADIO, NRF_RADIO_TASK_RXEN);
}

static void radio_isr(const void *arg)
{
	ARG_UNUSED(arg);

	if (nrf_radio_event_check(NRF_RADIO, NRF_RADIO_EVENT_CRCOK))
	{
		nrf_radio_event_clear(NRF_RADIO, NRF_RADIO_EVENT_CRCOK);

		uint8_t len = rx_buf[0];

		if (rx_cb && len <= RADIO_MAX_PAYLOAD)
		{
			/* Register holds a positive number meaning -dBm. */
			int8_t rssi = -(int8_t)nrf_radio_rssi_sample_get(NRF_RADIO);

			rx_cb(&rx_buf[1], len, rssi);
		}
	}
}

int radio_init(radio_rx_cb_t cb)
{
	int err;

	rx_cb = cb;

	err = hfxo_start();
	if (err)
	{
		return err;
	}

	err = radio_disable();
	if (err)
	{
		return err;
	}

	radio_configure();

	IRQ_CONNECT(RADIO_0_IRQn, 1, radio_isr, NULL, 0);
	irq_enable(RADIO_0_IRQn);

	rx_start();

	return 0;
}

int radio_send(const uint8_t *data, uint8_t len)
{
	int err;
	int ret = -ETIMEDOUT;

	if (len > RADIO_MAX_PAYLOAD)
	{
		return -EMSGSIZE;
	}

	/* Leave receive mode. */
	err = radio_disable();
	if (err)
	{
		rx_start();
		return err;
	}

	tx_buf[0] = len;
	memcpy(&tx_buf[1], data, len);
	nrf_radio_packetptr_set(NRF_RADIO, tx_buf);

	/* Ramp up, send, switch off: all chained in hardware. */
	nrf_radio_shorts_set(NRF_RADIO,
						 NRF_RADIO_SHORT_READY_START_MASK |
							 NRF_RADIO_SHORT_PHYEND_DISABLE_MASK);
	nrf_radio_event_clear(NRF_RADIO, NRF_RADIO_EVENT_DISABLED);
	nrf_radio_task_trigger(NRF_RADIO, NRF_RADIO_TASK_TXEN);

	for (int i = 0; i < STATE_TIMEOUT_US / 10; i++)
	{
		if (nrf_radio_event_check(NRF_RADIO, NRF_RADIO_EVENT_DISABLED))
		{
			ret = 0;
			break;
		}
		k_busy_wait(10);
	}

	if (ret)
	{
		radio_disable();
	}
	nrf_radio_event_clear(NRF_RADIO, NRF_RADIO_EVENT_DISABLED);

	rx_start();

	return ret;
}
