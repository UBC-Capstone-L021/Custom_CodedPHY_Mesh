/*
 * Radio layer: raw packets on BLE Coded PHY (125 kbps), no Bluetooth stack.
 * This is the only file that touches the RADIO peripheral.
 */
#ifndef RADIO_H_
#define RADIO_H_

#include <stdint.h>

#define RADIO_MAX_PAYLOAD 200

/*
 * Called for every packet received with a good checksum.
 * Runs in interrupt context: copy what you need and return quickly.
 * `data` is only valid during the call.
 */
typedef void (*radio_rx_cb_t)(const uint8_t *data, uint8_t len, int8_t rssi_dbm);

/* Start the crystal clock, configure the radio, begin listening. */
int radio_init(radio_rx_cb_t cb);

/*
 * Send one packet, then go back to listening.
 * Blocks until the packet has left the antenna (a few ms).
 * Call from one thread only.
 */
int radio_send(const uint8_t *data, uint8_t len);

/*
 * Stop listening for packets and turn off the radio only one thread calls this at a time.
 */
int radio_rx_off(void);

/*
 * Start listening for packets again only one thread can call this.
 */
void radio_rx_on(void);

#endif /* RADIO_H_ */
