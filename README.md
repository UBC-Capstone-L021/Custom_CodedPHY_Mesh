# Raw Coded PHY

A small custom mesh for battery powered nodes on the nRF54L15, using Bluetooth Coded PHY (125 kbps) for range. It drives the radio directly, with no Bluetooth stack.

## Goal

- Many nodes (designed for 16) run the same firmware. One of them, ID 0, is the receiver.
- Every node sends a data reading each second. The receiver gets it directly or through other nodes, within about 1 s over up to 5 hops (1 km at 200 m per hop). A node with no update for 5 s is shown as stale.
- The receiver can send commands to one chosen node and gets an acknowledgement back.
- Any node, including the receiver, may move.

## Status

| Step | What | State |
|---|---|---|
| 1 | Radio layer: send and receive raw Coded PHY packets | Written, builds, runs on hardware. |
| 2 | Node ID stored in flash, `id` shell commands | Written, builds, runs on hardware. |
| 3 | Per-node table, bundles, fake weights (unsynced) | Passed on hardware |
| 4 | Relay tester (`block <id>`) | Planned |
| 5 | Time slots and sync | Planned |
| 6 | Commands with acknowledgement | Planned |
| 7 | Channel hopping | Planned |

### Hardware progress: radio link

Two boards set to node_id 0 and node_id 1 are exchanging packets, with no transmit errors in this run (RSSI around -58 dBm).

![Two-board radio link test showing packet counts and RSSI](assets/radio-link-test.png)

### Hardware progress: mesh table

Step 3 passed on two boards. The `show` output displays each node's weight, battery, count, age, and stale status.

![Two-board mesh table output with weight, battery, count, age, and stale status](assets/step-3-mesh-table.png)

## Design decisions

| Topic | Decision |
|---|---|
| Stack | Write custom protocol, not Zephyr Bluetooth Mesh |
| Radio | Use Nordic radio HAL directly, Coded PHY 125 kbps |
| Spreading data | Gossip bundles: each node broadcasts its table of the freshest reading it knows for every node |
| Freshness | Each node numbers its own readings with a counter. A higher counter replaces a lower one. No clock involved. |
| Collisions | Time slots: 160 ms frame, 16 slots of 10 ms, slot number = node ID |
| Sync | Hearing any packet tells you where the frame is. On disagreement, follow the timing of the lowest ID. |
| Channel | Fixed (2476 MHz) first, hopping per frame later |
| Node ID | 0 to 15, set once with a shell command, kept in flash. One binary for all boards. |
| Receiver interface | Zephyr shell over the DK's USB serial port |

## Code layout

```
src/
  app/
    main.c            Start-up.
    shell_cmds.c      Commands typed over USB serial (`id`, `show`).
  radio/
    radio.c/.h        The only code that touches the radio hardware.
  mesh/
    mesh.c/.h         Per-node table and the bundles that spread it.
    node_id.c/.h      Node ID, loaded from and saved to flash.
  test/
    test_weights.c/.h Fake weight readings, test only.
prj.conf              Build configuration.
```

Planned: `mesh/sync.c` (slots).

```
main.c / shell
      │
   mesh layer        (step 3 onwards)
      │
   radio.c           radio_init(), radio_send(), receive callback
      │
   RADIO hardware
```

## The radio layer

- `radio_init(cb)` starts the crystal clock, configures the radio and starts listening.
- `radio_send(data, len)` stops listening, sends one packet (up to 200 bytes), then listens again. It blocks for a few ms.
- `cb(data, len, rssi)` is called from the interrupt for every packet that passes the checksum.

Packet on air:

```
preamble | address (4 B) | CI | TERM1 | length (1 B) | payload (0–200 B) | CRC (3 B) | TERM2
```

Our code only fills length and payload; the hardware adds the rest. The address is our own, so ordinary Bluetooth traffic is ignored. The CRC lets the receiver drop damaged packets. Whitening scrambles the bits with a fixed pattern so the receiver stays locked; it is not encryption.

Settings at the top of `radio.c`: channel 76 (2476 MHz), transmit power +8 dBm.

## Build and flash

Board: nRF54L15 DK. SDK: nRF Connect SDK v3.1.0.

From an nRF Connect SDK terminal in this folder:

```
west build -b nrf54l15dk/nrf54l15/cpuapp
west flash
```

Add `--pristine` to the build if `prj.conf` changed in a way that affects flash storage.

## Checking steps 1 and 2 on hardware

Open a serial terminal on each board at 115200 baud.

1. Flash two boards. Each prints `radio up`, then `TX count=N err=0` every second, and `RX len=4 count=N rssi=-xx dBm` for the other board's packets.
2. Type `id`: a fresh board answers "ID not set".
3. Type `id set 3`, power-cycle, and the boot line reads `node id: 3`.

