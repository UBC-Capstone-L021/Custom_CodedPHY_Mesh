# Raw Coded PHY

A small custom mesh for battery powered scale nodes on the nRF54L15.

- Up to 16 nodes run the same firmware. Node 0 is the receiver, where you read everything.
- Every node takes a weight reading each second. The receiver gets it directly, or through other nodes if it is too far away.
- It uses the long-range radio mode from Bluetooth (Coded PHY, 125 kbps), but it is **not Bluetooth**. There is no Bluetooth stack: our code talks to the radio chip itself.

Target: about 1 s from node to receiver over up to 5 hops (1 km at 200 m per hop). Any node may move.

## The layers

Each layer only talks to the one below it.

```mermaid
flowchart TD
    A["Shell and main<br/>commands you type, start-up"] --> B["Mesh<br/>what the bytes mean, who sends when"]
    B --> C["radio.c<br/>send a packet, receive a packet"]
    C --> D["Radio chip<br/>long-range coding, checksum, antenna"]
```

## 1. The radio layer

`radio.c` is our hardware abstraction layer: it is the only file that touches the radio, and it hides the chip behind three things.

| Call | What it does |
|---|---|
| `radio_init(cb)` | Starts the crystal clock, sets up the radio, starts listening. |
| `radio_send(data, len)` | Stops listening, sends one packet (up to 200 bytes), listens again. Takes a few ms. |
| `cb(data, len, rssi)` | Our function that the radio calls for every packet that arrives undamaged. |

There is no separate "on" and "off" call. The radio is always listening, except for the few ms it spends sending. Inside `radio.c` two small helpers do the switching: `rx_start()` turns listening on and `radio_disable()` turns the radio idle.

(`radio.c` itself is built on Nordic's `nrf_radio` helpers, which are thin wrappers around the chip's registers.)

### How we get Coded PHY

One line picks the mode:

```c
nrf_radio_mode_set(NRF_RADIO, NRF_RADIO_MODE_BLE_LR125KBIT);
```

From then on the chip does the long-range work by itself. We did not write any of it.

| The chip does | We only set |
|---|---|
| Sends each bit as 8 symbols, with error-correcting coding, so weak signals still decode | Frequency: 2476 MHz |
| Adds the preamble so a receiver can lock on | Power: +8 dBm |
| Scrambles the bits with a fixed pattern (whitening; not encryption) | Our own 4-byte address |
| Computes the checksum (CRC) when sending and checks it when receiving | Checksum size: 3 bytes |
| Measures signal strength (RSSI) | Largest packet: 200 bytes |

### RADIO peripheral data path

On transmit, EasyDMA reads packet bytes from RAM; the RADIO peripheral assembles the packet, adds CRC and whitening, then sends it. On receive, it reverses that path, checks the CRC and writes the packet bytes into RAM. Address matching and RSSI measurement are handled by the peripheral too.

![nRF54L15 RADIO peripheral data path between RAM, packet assembly, CRC, whitening, transceiver, and antenna](docs/img/radio-peripheral-data-path.png)

### Where it stops being Bluetooth

Bluetooth is built in layers. We borrow only the bottom one.

| Bluetooth layer | Do we use it? |
|---|---|
| Physical layer: how bits become radio waves (Coded PHY) | Yes, done by the chip |
| Link layer: advertising, connections, channel rules, timings | No, we have our own rules |
| Everything above | No |

So a phone cannot see these packets, and ordinary Bluetooth traffic never reaches our code, because it does not carry our address.

## 2. The packet on air

| Part | Size | Who fills it |
|---|---|---|
| Preamble | 80 µs | Chip |
| Address | 4 bytes | Chip, from our setting |
| Coding indicator and terminator | 5 bits | Chip |
| Length | 1 byte | `radio.c` |
| **Payload** | **0 to 200 bytes** | **The mesh** |
| Checksum (CRC) | 3 bytes | Chip |
| Terminator | 3 bits | Chip |

The mesh only ever sees the payload. A damaged packet fails the checksum and is dropped by the chip, so the mesh never sees it.

## 3. The node table and the bundle

**Table.** Every node keeps a table with 16 rows, one per node. A row is the latest reading known for that node.

| Field in a row | Size | Meaning |
|---|---|---|
| Counter | 1 byte | Goes up by 1 with every new reading. Only the node that owns the row changes it. |
| Weight | 4 bytes | Grams. |
| Battery | 1 byte | Percent. |

Each node also remembers, for every row, how long ago it last changed. That is never sent.

**Command row.** One extra row carries one command from node 0 to one node, and the answer back.

| Field | Size | Meaning |
|---|---|---|
| Counter | 1 byte | Command number. Only node 0 raises it: a new number is a new command. |
| Type and status | 1 byte | Low 4 bits: none, zero, tare, cal. High 4 bits: empty, pending, done, failed. |
| Target | 1 byte | The only node allowed to carry it out. 0xFF is kept free for "all nodes". |
| Value | 4 bytes | For cal: the known weight in grams. |

**Bundle.** A bundle is the whole table packed into one payload. Every packet in this mesh is a bundle.

| Part | Size | Meaning |
|---|---|---|
| Sender ID | 1 byte | Who sent this bundle. |
| Bitmap | 2 bytes | One bit per row: is this row real, or does the sender know nothing about that node? |
| 16 rows | 6 bytes each | The table. |
| Command row | 7 bytes | Always present. |

That is 106 bytes, always. It takes about 7.4 ms to send.

### Single-packet airtime estimate

The 106-byte bundle plus the 1-byte length field is 856 bits. With S=8 coding at 1 Msym/s, that data takes 6.848 ms; adding 592 µs for the other packet fields gives **7.440 ms on air**. Including the RX disable, TX ramp-up, TX disable, and RX ramp-up values shown gives an estimated **7.523 ms when the transmitting node cannot receive**, before software overhead. Those transition values come from BLE 1M timing references; Nordic does not list them specifically for Coded 125 kbps, so treat 7.523 ms as an estimate until measured on this mode. (The handwritten calculation below is for the older 115-byte bundle, 8.016 ms.)

![Updated handwritten Coded PHY packet airtime calculation, including radio transition timing](docs/img/single-packet-airtime.jpg)

## 4. The mesh rules

There are no routes and no destination addresses. Every node just keeps telling its neighbours what is in its table.

1. **A node only writes its own row.** Once a second it takes a reading and adds 1 to its counter.
2. **Every node broadcasts its bundle** once per frame (160 ms).
3. **Whoever hears a bundle compares it row by row with its own table.** A higher counter means newer, so that row replaces the stored one.
4. **A node never accepts its own row from someone else.**
5. **The command row has its own rule.** A higher command counter wins. With the same counter, done or failed beats pending. So the command spreads out from node 0, the target carries it out once and marks it done, and that mark spreads back to node 0 the same way. A target never carries out a command that is already marked done, so a rebooted target does not run it twice.

So a new reading spreads one hop per bundle until every node has it:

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

Nothing depends on a fixed path, so a node can move and the data finds whatever route exists.

**Freshness details**

- **Counter, not clock.** The counter wraps from 255 to 0. The comparison allows for that, so 2 counts as newer than 250.
- **Age.** The time since a node's copy of a row last changed. This is `age(ms)` in `show`. It is the time since the row arrived here, not since the reading was taken.
- **Stale.** A row older than 5 s is marked `STALE`: nothing newer has arrived by any route.
- **Reboot.** A restarted node counts from 0 again. Once its old row is stale, any different counter is accepted.

## 5. The sync plan

This part is designed and being written. It has not run on hardware yet. Today each node sends once per frame at whatever moment it happened to boot, so packets sometimes collide.

**The idea: take turns.** Time is cut into frames of 160 ms. A frame has 16 slots of 10 ms. A node sends only in the slot with its own number, so two nodes never talk at once.

| Slot | 0 | 1 | 2 | ... | 15 |
|---|---|---|---|---|---|
| Who sends | Node 0 | Node 1 | Node 2 | ... | Node 15 |

**How a node finds its slot.** Every bundle carries the sender's ID. If I hear node 3's bundle end, I know slot 3 began about 8 ms earlier, so I know where every other slot is, including mine. Nodes never change their clocks. Each one keeps a single number, "where slot 0 begins on my clock", and updates it from every bundle it hears.

For example, hearing node 4's bundle end at 60,016 µs places slot 0 at 12,000 µs. This node's next turn, in slot 7, begins at 82,000 µs.

![Example of using a received bundle's end time to find slot 0 and the node's next send slot](docs/img/slot-timing-example.png)

**Who is allowed to send**

- **Node 0 always sends.** It is the only node that may start talking into silence.
- **Every other node sends only while its row for node 0 is fresh** (changed within the last 10 s). If the receiver is gone, the whole mesh goes quiet and just listens.
- **When node 0 comes back**, its neighbours hear it and start again, then their neighbours, one hop per frame.
- **At boot, node 0 listens for a few frames first** and joins the existing timing if a mesh is already running.

**Known weak spot.** If a group of nodes walks away together and comes back, or node 0 leaves for a short while, two timings can exist for a moment. The result is some collisions until it settles, not a dead mesh.

**Power: the listen list.** Listening is where the battery goes: a node sends for about 7.5 ms per frame but could listen for 150 ms. So each node switches its radio on only for the slots worth hearing.

- A **neighbour** is a node whose own bundle this board heard (relayed rows do not count).
- In a normal frame the radio is on only in the neighbours' slots, and off in every other slot.
- **Every 10th frame is a scan frame:** the radio is on in every slot. Anyone heard joins the list, so a node that walks into range is found within 1.6 s.
- A neighbour **not heard for 5 frames in a row** (0.8 s) leaves the list. It moved away, or the mesh went quiet. A single lost packet does not drop it.
- **Node 0 always listens in every slot.** It is the receiver, and it is the one that must hear a new node first.
- The switch happens halfway through the gap between two slots' bundles (about 1.2 ms before a slot), so a slightly early or late bundle is never cut.

When node 0 leaves and the mesh goes quiet, every list empties and nodes only listen in scan frames, 1 frame in 10. `show` prints the list as `listen: 1 2`. The two numbers are `LISTEN_SCAN_FRAMES` and `LISTEN_DROP_MISSES` in [listen.h](src/mesh/listen.h).

## Status

| Step | What | State |
|---|---|---|
| 1 | Radio layer: send and receive raw Coded PHY packets | Passed on hardware |
| 2 | Node ID stored in flash, `id` commands | Passed on hardware |
| 3 | Table, bundles, fake weights | Passed on hardware |
| 4 | Relay tester (`block <id>`, `via` and `rssi` columns) | Passed on hardware |
| 5 | Time slots and sync | Skeleton in place, logic being written |
| 6 | Commands with acknowledgement | Planned |
| 7 | Channel hopping | Planned |

### Radio link (step 1)

Two boards exchanging packets, no transmit errors, RSSI around -58 dBm.

![Two-board radio link test showing packet counts and RSSI](docs/img/radio-link-test.png)

### Mesh table (step 3)

Two boards, each showing both rows with weight, battery, count and age.

![Two-board mesh table output with weight, battery, count, age, and stale status](docs/img/step-3-mesh-table.png)

### Relaying (step 4)

Three boards on a desk, left to right: 0, 1 and 2. Board 0 ignores node 2 and board 2 ignores node 0, so they can only learn about each other through board 1. Each shows the other as `via 1` with a rising count. When node 2 stops, it turns `STALE` on the others.

![Three-board relay test: boards 0 and 2 block each other and still see each other's rows via board 1](docs/img/step-4-relay-test.webp)

This proves one relay hop in both directions. It does not prove more than two hops or real range.

### Radio timing (`txtime`)

The 5-second test (115-byte bundle, before the command row) measured 29 sends: 8078 µs minimum, 8078 µs mean, and 8081 µs maximum. Against the calculated 8016 µs airtime, the slowest send leaves 1919 µs in the 10 ms slot. All sends passed.

![Five-second radio timing test: 29 sends fit within the 10 ms slot](docs/img/radio-timing-test.png)

## Design decisions

| Topic | Decision |
|---|---|
| Stack | Our own protocol, not Zephyr Bluetooth Mesh |
| Radio | Coded PHY 125 kbps, driven directly through Nordic's `nrf_radio` helpers |
| Spreading data | Every node broadcasts its whole table (gossip) |
| Freshness | A counter per node. Higher replaces lower. No clock involved. |
| Collisions | Time slots: 160 ms frame, 16 slots of 10 ms, slot = node ID |
| Sync | Any heard bundle sets the timing. Node 0 always sends; others only while node 0's row is fresh. |
| Channel | Fixed at 2476 MHz first, hopping later |
| Node ID | 0 to 15, set once with a shell command, kept in flash. One binary for all boards. |
| Receiver interface | Zephyr shell over the DK's USB serial port |

## Code layout

```
src/
  app/
    main.c            Start-up.
    shell_cmds.c      Commands typed over USB serial (id, show).
    node_id.c/.h      Node ID, loaded from and saved to flash.
  radio/
    radio.c/.h        The only code that touches the radio hardware.
  mesh/
    mesh.c/.h         The send thread and the receive handler. mesh.h is the public API.
    table.c/.h        The per-node table and the bundle bytes that carry it.
    sync.c/.h         When this node sends (slots).
  test/
    test_weights.c/.h Fake weight readings, test only.
    relay_test.c/.h   Relay testing only: block, via and rssi.
    sync_test.c/.h    Sync testing only: the rx command.
    radio_timing_test.c/.h  Radio timing testing only: the txtime command.
docs/
  PLAN.md             Step-by-step plan to the final product.
  TESTING.md          Every test, with steps and expected numbers.
  system-map.html     Picture of the whole firmware: start-up line, loops, shared data.
  img/                Images used by these docs.
prj.conf              Build configuration.
Kconfig               Defines the CONFIG_RELAY_TEST switch.
```

The relay test tools are built only when `CONFIG_RELAY_TEST=y` in `prj.conf`. Set it to `n` and they are gone from the firmware.

## Shell commands

Open a serial terminal on each board at 115200 baud.

| Command | What it does |
|---|---|
| `id` | Show this board's ID. |
| `id set <n>` | Store the ID (0 to 15) in flash. 0 is the receiver. |
| `show` | Print the table 5 times, one second apart. |
| `block <id>` | Relay test: ignore every packet from that node, as if it were out of range. Cleared by a reboot. `block` alone lists what is blocked. |
| `unblock <id>` | Relay test: hear that node again. |
| `txtime` | Radio timing test: measure for 5 s how long each send takes, compared with the air time and the slot. |
| `rx` | Sync test: measure for 5 s how many bundles and readings this board received from each node, and how many it missed. |
| `range <m> [s]` | Range test: measure packet loss from each other board for `s` seconds (default 60) at `m` metres, and print one CSV line. `range csv` reprints every stop, `range clear` forgets them. Needs `CONFIG_RANGE_TEST=y` on both boards. See T18 in [TESTING.md](docs/TESTING.md). |
| `cmd` | Show the command row this board holds: number, type, target, value, status. `show` prints the same line under the table. |
| `cmd zero <id>`, `cmd tare <id>`, `cmd cal <id> <grams>` | Receiver only. Send a command to one node and wait up to 5 s for its answer. Prints `done` with the time it took, `refused`, or `no answer`. On no answer the command is withdrawn, so it cannot run late. For now the target only prints the command; it does not change the fake weight yet. |

Columns of `show`:

| Column | Meaning |
|---|---|
| `weight(g)`, `batt`, `count` | The row's reading and its counter. |
| `age(ms)` | Time since this board's copy of the row last changed. Over 5000 adds `STALE`. |
| `via` | Relay test: `direct` if the row came from the node itself, otherwise the ID of the board that passed it on. `-` for the board's own row. |
| `rssi` | Relay test: signal strength in dBm of the last packet heard from that node's own radio. Blocked packets do not count. |

## nRF54L15 radio timing reference

RADIO task timings from Nordic's [nRF54L15 radio timing specification](https://docs.nordicsemi.com/r/bundle/ps_nrf54l15/page/_tmp/nrf54l15/autodita/radio/parameters.radio_timing.html?contentId=eBoA15iVbOySpRZW~tBO5A); values are typical unless marked maximum. TXEN/RXEN to READY is ramp-up time after the channel frequency is configured. “Fast” means fast ramp-up is enabled.

| Mode | Operation | Spec value |
|---|---|---:|
| BLE 1M | TXEN → READY, normal ramp-up (150 µs TIFS condition) | 140 µs |
| BLE 1M | TXEN → READY, fast ramp-up (150 µs TIFS condition) | 40 µs |
| BLE 1M | RXEN → READY, normal ramp-up | 134 µs |
| BLE 1M | RXEN → READY, fast ramp-up | 40 µs |
| BLE 1M | TX DISABLE → DISABLED | 2 µs |
| BLE 1M | RX DISABLE → DISABLED | 1 µs |
| BLE 2M | TX / RX DISABLE → DISABLED | 2 / 1 µs |
| IEEE 802.15.4 | TXEN → READY, normal / fast ramp-up | 130 / 40 µs |
| IEEE 802.15.4 | RXEN → READY, normal / fast ramp-up | 130 / 40 µs |
| IEEE 802.15.4 | TX / RX DISABLE → DISABLED | 18 / 0.2 µs |
| IEEE 802.15.4 | RX-to-TX turnaround, maximum | 17 µs |

These are radio startup/turnaround timings, not packet airtime or mesh latency. The BLE figures above are for 1M/2M, **not** the project's current BLE Coded 125 kbps mode; use the matching mode's specification when budgeting Coded PHY timing.

## Build and flash

Board: nRF54L15 DK. SDK: nRF Connect SDK v3.1.0.

From an nRF Connect SDK terminal in this folder:

```
west build -b nrf54l15dk/nrf54l15/cpuapp
west flash
```

Add `--pristine` if `prj.conf` or `Kconfig` changed.

## Checking it on hardware

1. Flash two boards. On each, type `id set 0` and `id set 1`, then power-cycle. The boot line reads `node id: 0` or `node id: 1`.
2. Type `show` on either board. Both rows appear, with weights near 0 to 99 and 1000 to 1099 and counts rising each second.
3. Unplug one board. Its row turns `STALE` on the other after 5 s, and recovers when it is plugged back in.
4. For relaying, use three boards and follow the step 4 description above.
