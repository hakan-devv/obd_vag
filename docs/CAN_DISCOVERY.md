# CAN and OBD discovery

## Reference implementation review

The reference reader's `Basic_Code/CAN.ino` iterates four candidates:
11-bit/250 kbit/s, 29-bit/250 kbit/s, 11-bit/500 kbit/s, and 29-bit/500
kbit/s. For each it starts the ESP32 TWAI in `TWAI_MODE_NORMAL`, sends Mode 01
PID `00`, and treats `readData() > 0` as connection success. The library
`src/OBD2_CanBus.cpp` uses the same selection and check; `readData()` accepts
only a short hard-coded response-ID list and does not validate a positive
`41 00` payload before setting connection status. Normal mode also enables
transmission/ACK before the candidate has been established.

Sources:

- [OBD2_CAN_Bus_Reader Basic_Code/CAN.ino](https://github.com/muki01/OBD2_CAN_Bus_Reader/blob/main/Basic_Code/CAN.ino)
- [OBD2_CAN_Bus_Library src/OBD2_CanBus.cpp](https://github.com/muki01/OBD2_CAN_Bus_Library/blob/main/src/OBD2_CanBus.cpp)

This project retains the four tested CAN combinations but uses a passive
Listen-Only phase before any diagnostic request. A combination is eligible for
active verification only after at least three valid, non-RTR frames repeat the
same identifier, DLC, and identifier width during its 1.8-second listen window,
in either identifier width. Passive traffic proves CAN activity at that bitrate;
its identifier width does not select the OBD addressing format. With active
transmission enabled, the configured candidate is probed first, and a valid OBD
response determines whether that format works. This accommodates the bench simulator's 500 ms
discovery beacon and its bounded TX wait when the listener does not ACK, while
preserving the three-frame evidence threshold. Some gateways show only 29-bit
gateway traffic on the OBD bus while OBD-II responses still use the standard
11-bit response family. The other width remains available at the same bitrate
if active verification fails. The actual OBD width (11-bit `0x7DF` or 29-bit
`0x18DB33F1`) is confirmed only by the active probe. An increase in the TWAI
bus-error counter during passive listening rejects the candidate. The
candidate is accepted for OBD only when an ISO-TP response from the
corresponding response-ID family matches the outstanding Mode 01 PID `00`
request and contains the exact positive `41 00` support bitmap.

## Runtime behavior and safety

- The initial candidate is the currently configured CAN combination, followed by
  the other supported combinations. TWAI timing and ID format are changed only
  in Configuration mode, then verified by the driver.
- The Listen-Only phase accepts both standard and extended frames; it does not
  ACK or transmit. `can_receive()` reports only frames the TWAI driver accepted as
  valid, and the discovery state machine additionally checks RTR, repeated
  ID/DLC, and TWAI bus-error counter changes.
- The TWAI RX queue holds 256 frames. Hardware filtering remains accept-all;
  a dedicated RX task applies the existing software response filter and hands
  frames to the protocol loop through a second 1024-frame queue. Driver mode
  changes synchronize with that task and clear the handoff queue. The protocol
  loop services the handoff queue at a 5 ms target interval. `RX-missed`
  and `RX-overrun` are TWAI counters; `handoff-dropped` separately counts
  frames lost when the second queue fills. Neither queue guarantees loss-free
  reception.
- A single-shot TX has no software TX queue. The protocol task waits for the
  TWAI completion alert and retries up to two times only after a failed
  transmission accompanied by arbitration loss and no new bus errors.
  Success means the CAN controller reported a successful transmission, not that
  the target ECU processed the request. If completion remains uncertain after
  50 ms, the controller is stopped and restarted rather than allowing a stale
  request to transmit later. Already queued TWAI RX frames are moved to the
  handoff queue before restart, but traffic during the stop can still be lost;
  the uncertain transmission is not automatically retried.
- DID discovery does not classify an unsent request or failed ISO-TP flow
  control as an unsupported DID. It retries the DID after a short TX-error
  backoff; normal ECU response timeouts and NRC handling remain unchanged.
- Manual DID scans wait for the UDS transaction's terminal event, including
  extended response-pending deadlines. Stopping a scan aborts its transaction.
- Display updates are handed to a separate task, with pending values coalesced
  by PID/DID. The latest decoded value, title and state are copied before
  publishing; LVGL locking and rendering no longer block the protocol loop.
- Console input is queued and executed by the OBD polling loop, so runtime
  commands do not change its protocol state concurrently from the input task.
  A full command queue rejects the command and logs a warning.
- UART0 is the single input for console commands and the CAN bridge. `p`
  requests manual mode and waits for active diagnostics to finish; press `p`
  again to resume. PID/DID values may become stale while manual mode is active.
  The bridge grants `S` only in manual mode, and releases CAN before reporting
  `OK AUTO`. It returns to automatic mode after 120 seconds of inactivity.
  `0`/`1` continue to control the PID scheduler independently of manual mode.
- Close the serial monitor before opening `python can_cli.py COM3` on the same
  port (the CLI defaults to COM14 when no port is supplied). The CLI requests
  manual mode, waits for confirmation, and reports whether release is confirmed
  on exit. `Q` exits; after 120 seconds idle, the next manual command requests
  ownership again. On a missing bridge response the CLI exits instead of sending
  another query into an uncertain transaction. Opening a port
  can reset some boards despite disabling DTR/RTS. `S <ID> <DLC> <BYTES...>`
  takes hexadecimal bytes and pads missing bytes with zero. `B` accepts only
  the currently verified bitrate. Incoming frames are limited by the active
  software filter: standard `7E8`-`7EF` and `610`-`61F`, or extended
  `18DAF1xx`. Automatic ISO-TP flow control covers matched standard/29-bit
  OBD addressing, not BMW's extended addressing; frames are displayed raw.
  ECU diagnostic-session changes can persist after manual mode ends.
- With `CONFIG_OBD_ACTIVE_TX=n`, repeated traffic identifies a bitrate and the
  configured candidate is retained as the passive configuration; observed
  frame width does not select an OBD response format. Neither proves the OBD
  response format or that OBD service is available. The firmware does not transmit or ACK.
  Passive response channels are allocated by the actual received frame format,
  up to the existing channel limit.
- With `CONFIG_OBD_ACTIVE_TX=y`, a candidate with passive traffic evidence is
  switched to response-ID filters and Normal mode before active Mode 01 `00`
  verification. One Mode 01 `00` timeout is retried once before the candidate
  is rejected. There are no diagnostic requests during candidate scanning.
- When a candidate is rejected, the opposite CAN ID width at the same bitrate
  is tried next when available. The bitrate is not changed for this fallback;
  discovery advances to another bitrate only after both ID widths at the
  current bitrate have been tried.
- Each active verification attempt logs `[VERIFY_DIAG]` with changes in TWAI
  TX-success alert batches, TX failures, arbitration losses, RX losses
  (including the handoff queue) and bus
  errors, plus queue depths and the number of response frames delivered to the
  application. If a response frame was delivered, its last ID and data are
  logged. Alert batches can coalesce and counters cover the whole bus/driver
  interval; they do not prove which request was transmitted or which ECU
  received it. A CAN analyser is needed to verify the frames on the wire.
- A negative response, malformed bitmap, or timeout rejects that candidate and
  resumes Listen-Only scanning. If all candidates fail or no traffic is
  observed, discovery reports an inconclusive result, leaves TWAI in
  Configuration mode, and retries after five seconds; it does not fall back to
  a guessed configuration.
- Discovery is intentionally passive until it sees repeated valid CAN frames.
  A request/response-only bench ECU that sends no unsolicited frames will
  therefore remain silent: the firmware will not send its first `01 00` request
  on a silent bus. For a bench test, configure the simulator to periodically
  transmit a valid CAN frame, or add a separately controlled bench-probe mode;
  do not make silent-bus transmission automatic for vehicle use.
- A valid bitmap locks the CAN configuration and hands off to the supported-PID
  bitmap discovery and polling scheduler.

## Bench wiring notes

- ESP32 TWAI pins are logic-level signals and require an external CAN
  transceiver. The standard TJA1051 variant requires 4.5-5.5 V and its logic
  levels are tied to VCC; do not power it at 3.3 V or connect its 5 V RXD
  output directly to an ESP32 GPIO. Use a 3.3 V-I/O variant such as TJA1051T/3
  with VIO wired appropriately, or a suitable level translator. See the
  [NXP TJA1051 datasheet](https://www.nxp.com/docs/en/data-sheet/TJA1051.pdf).
- Terminate a two-ended bench bus with 120 ohms at each physical end. With
  power off, approximately 60 ohms across CANH and CANL is expected when both
  terminations are present. Ensure the two nodes also share ground.
- The current board uses ESP32 TWAI with an external TJA1051-family transceiver,
  not an MCP2515. The configured TWAI pins are TX GPIO 17 and RX GPIO 18.

## Vehicle validation status

Earlier firmware discovery and OBD verification runs covered three real
vehicles; [../test_logs](../test_logs) contains those captures. They predate the
CrowPanel/TWAI migration and do not validate the current hardware integration.

## Scope and limits

Only 250/500 kbit/s CAN with 11-/29-bit identifiers are searched. This is not
an automatic detector for every CAN bitrate, SAE J1850, ISO 9141/K-line, or
other diagnostic transports. Passive traffic is evidence for a CAN candidate,
not proof of OBD-II compatibility; only the active, explicitly enabled
`41 00` exchange verifies an OBD Mode 01 endpoint. Error counters are not used
as bitrate evidence; a TWAI bus-error increase rejects a candidate but does not
identify the correct bitrate by itself. Historical real-vehicle validation is
limited to the vehicles in the project log set and is not a blanket claim for
every ECU or every bus.
