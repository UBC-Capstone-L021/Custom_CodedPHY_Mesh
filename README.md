# Raw Coded PHY

A small custom mesh for battery powered nodes on the nRF54L15, using Bluetooth Coded PHY (125 kbps) for range. It drives the radio directly, with no Bluetooth stack.

## Goal

- Many nodes (designed for 16) run the same firmware. One of them, ID 0, is the receiver.
- Every node sends a data reading each second. The receiver gets it directly or through other nodes, within about 1 s over up to 5 hops (1 km at 200 m per hop). A node with no update for 5 s is shown as stale.
- The receiver can send commands to one chosen node and gets an acknowledgement back.
- Any node, including the receiver, may move.

## How the mesh works

There are no routes and no addresses. Every node keeps the same small table and keeps telling its neighbours what is in it.

1. **Every node holds a table with one row per node** (16 rows). A row is that node's latest reading: a counter, the weight, the battery level and an ack byte.
2. **A node only ever writes its own row.** Once a second it takes a new reading and adds 1 to its counter.
3. **About five times a second each node broadcasts its whole table** in one packet, called a bundle.
4. **Whoever hears a bundle compares it row by row with its own table.** A row with a higher counter is newer, so it replaces the stored one. A node never accepts its own row from someone else.
5. **Newer rows therefore spread one hop per bundle** until every node has them. A node that is out of range of the receiver is still seen, because the nodes in between pass its row along.

```mermaid
sequenceDiagram
    participant N2 as Node 2 (far)
    participant N1 as Node 1 (relay)
    participant N0 as Node 0 (receiver)
    Note over N2: new reading<br/>row 2 counter 49 → 50
    N2->>N1: bundle
    Note over N1: row 2: 50 is newer than 49, store
    N1->>N0: bundle
    Note over N0: row 2: 50 is newer than 49, store
    N1->>N2: the same bundle
    Note over N2: row 2 is my own, ignore
```

Because nothing depends on a fixed path, any node can move and the data finds whatever route exists.

### The bundle

```
byte 0      bytes 1-2          then 16 rows of 7 bytes                      = 115 bytes
sender ID | bitmap of rows   | row 0 | row 1 | ... | row 15
            that are real

row: counter | weight (4 bytes, grams) | battery % | ack
```

Rows the sender knows nothing about are still in the packet, but their bitmap bit is 0 and they are skipped.

### Freshness and stale rows

- **Counter, not clock.** The counter is one byte and wraps from 255 to 0; the comparison allows for that, so 2 counts as newer than 250.
- **Age.** Each node times how long ago its copy of a row last changed. This is the `age(ms)` column in `show`. It is local and never sent. It is the time since the row reached this node, not the time since the reading was taken.
- **Stale.** A row whose age passes 5 s is marked `STALE`: no newer reading has arrived by any route.
- **Reboot.** A node that restarts begins counting from 0 again. Once its old row has gone stale, any different counter is accepted.

### Not there yet

Nodes currently send at slightly random moments, so packets sometimes collide. Time slots (step 5) fix that. Commands from the receiver (step 6) will travel the same way, in the receiver's own row, with the `ack` byte as the reply.

## Status

| Step | What | State |
|---|---|---|
| 1 | Radio layer: send and receive raw Coded PHY packets | Written, builds, runs on hardware. |
| 2 | Node ID stored in flash, `id` shell commands | Written, builds, runs on hardware. |
| 3 | Per-node table, bundles, fake weights (unsynced) | Passed on hardware |
| 4 | Relay tester (`block <id>`, `via` and `rssi` columns) | Passed on hardware |
| 5 | Time slots and sync | Planned |
| 6 | Commands with acknowledgement | Planned |
| 7 | Channel hopping | Planned |

### Hardware progress: radio link

Two boards set to node_id 0 and node_id 1 are exchanging packets, with no transmit errors in this run (RSSI around -58 dBm).

![Two-board radio link test showing packet counts and RSSI](assets/radio-link-test.png)

### Hardware progress: mesh table

Step 3 passed on two boards. The `show` output displays each node's weight, battery, count, age, and stale status.

![Two-board mesh table output with weight, battery, count, age, and stale status](assets/step-3-mesh-table.png)

### Hardware progress: relaying

Step 4 passed on three boards on a desk. Board 0 ignores node 2 (`block 2`) and board 2 ignores node 0 (`block 0`), so the two can only learn about each other through board 1. Left to right: boards 0, 1 and 2. Board 0 shows node 2 as `via 1` and board 2 shows node 0 as `via 1`, both with rising counts. When node 2 stops, it turns `STALE` on the others.

![Three-board relay test: boards 0 and 2 block each other and still see each other's rows via board 1](assets/step-4-relay-test.webp)

This proves one relay hop in both directions. It does not prove more than two hops or real range.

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
    relay_test.c/.h   Relay testing only: `block`, `via` and `rssi` columns.
prj.conf              Build configuration.
Kconfig               Defines the CONFIG_RELAY_TEST switch.
```

The relay test tools are built only when `CONFIG_RELAY_TEST=y` in `prj.conf`. Set it to `n` and they are gone from the firmware.

## Shell commands

| Command | What it does |
|---|---|
| `id` | Show this board's ID. |
| `id set <n>` | Store the ID (0 to 15) in flash. 0 is the receiver. |
| `show` | Print the table 5 times, one second apart. |
| `block <id>` | Relay test: ignore every packet sent by that node, as if it were out of range. Cleared by a reboot. `block` alone lists what is blocked. |
| `unblock <id>` | Relay test: hear that node again. |

Columns of `show`:

| Column | Meaning |
|---|---|
| `weight(g)`, `batt`, `count` | The row's reading and its counter. |
| `age(ms)` | Time since this board's copy of the row last changed. Over 5000 adds `STALE`. |
| `via` | Relay test: `direct` if the row came from the node itself, otherwise the ID of the board that passed it on. `-` for the board's own row. |
| `rssi` | Relay test: signal strength in dBm of the last packet heard from that node's own radio. Blocked packets do not count. |

Planned: `mesh/sync.c` (slots).

```
main.c / shell
      │
   mesh layer        table and bundles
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

