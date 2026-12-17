# Implementation and validation status

> **Migration note:** The build sizes, protocol-test results, and physical-vehicle
> validation below describe the pre-CrowPanel/MCP2515 firmware. They do not
> validate the current native-TWAI/CrowPanel migration.

## Current CrowPanel/TWAI migration

- Mode 01 PID 0x33 (barometric pressure) is retained in the decoder catalog but
  omitted from dashboard pages. While PID 0x0B is visible, PID 0x33 is polled
  every second as a prioritized page dependency. The PID 0x0B card shows
  manifold absolute pressure minus fresh barometric pressure (gauge pressure);
  it shows `--` instead of the absolute value whenever either input is invalid
  or stale. kPa values continue to be rendered in bar by the dashboard.
- The `vehicle_ui_updates` task takes one LVGL lock for a batch of queued
  updates (released when the queue is empty or after about 10 ms) instead of one
  lock per item, and redraws after a DID add/remove only when the visible page
  or page count changed. `[UI_TASK]` (every 5 s) reports items, per-item time,
  lock wait, rebuilds/skipped rebuilds and the longest page render. On the
  simulator `ui_avg` fell from about 150-220 ms to about 35 ms with no watchdog.

- `[LCD_FLUSH]` reports cumulative draw attempts, submission results and flush
  ready calls every five seconds from a low-priority CPU 0 task. `pending_ms`
  is the age of an unfinished attempt; `avg_us` and `max_us` measure from the
  draw call to flush-ready, including setup and queueing, not just SPI wire time.
  A callback may occur before the draw call returns, so snapshots can briefly
  show more ready calls than completed submission results. An unsuccessful draw
  remains pending until a ready call arrives. LVGL waits for that completion on
  a binary semaphore instead of spinning; stale signals are checked against the
  pending state and never release an unfinished buffer. A failed or missing
  completion remains pending and is reported, not falsely marked complete.
  `waits`/`wait_max_us` describe semaphore wait callbacks. `handlers` counts
  completed `lv_timer_handler` calls; `handler_ms` and `handler_max_ms` are
  their current and maximum wall times, including blocked and preempted time.
- On the ESP32-S3 with the CAN ECU simulator attached, the semaphore change
  was observed for 145 seconds over two serial captures: no watchdog or
  display transfer failures appeared, while PID and DID traffic continued.
  At 161 seconds uptime, 17,722 transfers had completed and the largest
  observed `lv_timer_handler` wall time was 201 ms. This is a simulator test,
  not a long-duration or physical-vehicle validation.
- Production build passes with ESP-IDF v5.5.2 and Python 3.11.2.
- The latest ESP32-S3 application image is 0xBB1D0 bytes, with 27% free in the
  1 MiB app partition.
- The legacy TWAI API, CrowPanel display/touch components, LVGL 9.6.0,
  esp_lvgl_port 2.9.0, and the updated landscape vehicle UI compile successfully.
- An initial board boot log reported successful PSRAM, ST7789, FT6336U, and
  LVGL initialization. The user reported noisy output and incorrect portrait
  orientation; the landscape rotation and temporary UI layout changes still
  require a reflash and visual confirmation.
- An initial bench run with an ESP32-C3/MCP2515 ECU simulator and TJA1051
  reported no received CAN frames. The simulator's unsolicited-frame behavior,
  transceiver/module logic-level compatibility, and wiring still need
  verification. No current-firmware vehicle validation has been run.

## Previous firmware status (historical)

- The production firmware for the ESP32-S3 builds successfully under ESP-IDF
  v5.5.2.
- An earlier protocol-test image build ran 24 tests successfully on the target
  hardware. The current source has additional tests for BMW extended addressing
  and transmission-temperature candidates; these new tests compile in the
  protocol-test image but have not yet been run on target hardware.
- Real CAN validation was performed on three vehicles and the resulting logs
  are stored in [../test_logs](../test_logs): BMW 420 Gran Coupe 2014, Fiat
  Grande Punto IAW5SF3, and Skoda Octavia.
- The firmware successfully handled live traffic on both 11-bit and 29-bit
  response families, accepted real `41 00` support-bitmap responses, and
  decoded supported PID values into numeric dashboard outputs. Unsupported PIDs
  are intentionally omitted rather than fabricated.
- The ISO-TP path, CAN discovery, and parameter decoding were exercised against
  real vehicle traffic and not only against simulator or loopback-only inputs.
  - The OEM DID catalog currently has 404 descriptors; `auto_query_allowed` is
    false for all of them. Manual `d` is an explicit broad scan, not profile-gated:
    it tries source-backed candidates by ECU role and configured route and logs
    candidate interpretations as unverified. It does not imply the connected
    vehicle supports those candidates.

## Previous build and live validation evidence (historical)

- ESP-IDF v5.5.2 production firmware builds successfully for ESP32-S3. The
  app image is 307,712 bytes (`0x4B200`), with 71% free in the 1 MiB app
  partition.
- An earlier protocol-test image was 239,632 bytes (`0x3A810`), with 77% free
  in the app partition; its 24 tests passed when flashed and run on the ESP32-S3
  over COM13. Those measurements/results predate the current BMW additions and
  are not results for the latest test image.
- Live vehicle logs confirm real OBD traffic and valid responses:
  - BMW 420 Gran Coupe 2014: engine RPM values around 780-782 rpm, throttle
    about 84.71%, and calculated engine load around 23-25% from live CAN data.
  - Fiat Grande Punto IAW5SF3: 29-bit extended response family `0x18DAF110`
    with valid live OBD requests and decoded throttle values near 85.88%.
  - Skoda Octavia: 11-bit `0x7E8/0x7E9` response family with valid decoding,
    including control module voltage around 12.36 V.
- `git diff --check` passes.

## Diagnostic pacing and latency

- Active polling uses a configurable 0-100 ms application gap (default 0 ms)
  after a completed Mode 01 or UDS transaction; response timeouts also release
  the request slot and start the same gap. Increase the gap if an ECU responds
  poorly under the resulting polling load. The application polls at a 1 ms
  interval and runs above UI tasks but below the CAN receive task.
- Mode 01 response timeout adapts to four times the latency EMA, clamped to
  200-600 ms. A timeout temporarily raises a floor to 1.5 times the timeout;
  three consecutive successful responses clear that floor. A valid reply from
  the previously known ECU for an expired PID may still update that PID for up
  to one second, but cannot complete a different PID's outstanding request.
- `[SCHED]` reports five-second request throughput, Mode 01 and UDS `0x22`
  latency EMA/p95, timeout percentage and pending-response p95. UDS `0x78`
  wait time is measured separately. These measurements are diagnostic telemetry
  and do not change request selection or pause DID discovery. `ui_avg`, `ui_max`
  and `ui_samples` report the event-to-LVGL-update delay for valid visible
  readings in the same interval; they do not measure display flush time.
  `pid_pub`, `pid_tail`, `did_pre`, `did_pub`, `did_tail` and `done_tx`
  are interval averages, maxima (milliseconds) and sample counts in
  `avg/max/count` format.
  `pid_pub` measures PID payload processing through return from the UI update
  call; `did_pre` measures a completed UDS response reaching the DID handler;
  `did_pub` measures DID handling through return from the UI update call.
  `pid_tail` and `did_tail` measure the following PID or DID processing,
  including formatting and queuing its log messages.
  These measure software processing after dequeue, not physical CAN arrival or
  guaranteed display publication. `done_tx` measures a completed diagnostic
  transaction to the next successfully submitted diagnostic request and can
  include the configured gap, idle time, and manual/identity work; it is not
  solely scheduler overhead or a hardware CAN transmit timestamp.
- The five active-page metrics share one PID/DID focus list. Newly visible
  metrics become due immediately; page metrics take precedence over auxiliary
  header and background refresh work, and simultaneous page PID/DID work
  alternates. A due header PID or fallback DID becomes eligible for priority
  refresh before its aging threshold, even if page work is continuously due;
  consecutive header refreshes yield to ready page metrics. Slow or missing ECU
  responses can still make readings stale; normal timeout rules apply.
  During discovery at most two other successful requests may be
  interleaved before the next untested DID probe; this keeps the candidate
  pass progressing even under continuous page load. Positive readings publish
  immediately, and a timeout skips that untested candidate for the discovery
  pass; one silent TCU route probe skips the remaining TCU candidates. Background DID refresh
  continues after discovery without a Mode 01-turn quota. The explicit manual
  `d` scan remains an override and disables Mode 01 polling while it runs.
- `[PAGE]` logs only the one-based page number, current total and metric count
  when the displayed page changes. PID requests and decoded values, and DID
  responses during discovery and active polling, remain logged individually.
  Scheduler and TWAI summaries also use the diagnostic log queue.
  Their output is queued for a separate log task, with event-time timestamps;
  other tasks' synchronous logs may appear between queued messages. If the
  queue fills, polling waits rather than silently discarding logs. Manual CAN
  mode waits for queued output to drain before taking over the shared UART.
  Queue data resides in PSRAM, while its control object and log task stack use
  internal RAM. If the queue or task cannot be created, an error and warning
  are logged and diagnostics continue with synchronous output, which can slow
  polling. The queue holds 1024 messages; full-queue warnings are limited to
  one per five seconds and include the cumulative full-event count. `[SCHED]`
  reports queued messages/capacity (`log_q`), outstanding messages including
  the log task and a blocked producer (`log_pending`), the peak outstanding
  count (`log_pending_peak`), and cumulative full events (`log_full`).
  Finite buffering cannot absorb sustained output faster than UART; PSRAM
  contents are lost on reset or power-off. Manual CAN retains its five-second
  drain timeout and can refuse to activate when the backlog takes longer.
- Scheduler timing is refreshed after processing received frames and other
  work, so it does not defer a ready request based on the previous poll's
  timestamp. This does not bypass the configured inter-request gap or ECU
  response time, and the change still needs simulator and vehicle validation.
- The unified focus, discovery, and arbitration behavior has focused protocol
  tests but has not been validated on a physical vehicle.

## Profile-based supported-DID polling (automatic VEH layer)

- The VEH identity layer starts automatically once the CAN link is locked and the ECU
  channel exists (alongside the PID bitmap, no bitmap restart). `v` re-runs it manually
  and also restarts the bitmap. VEH reads the core list plus every `vag-uds-identity`
  catalog DID (ISO 14229 F180-F19F etc.), so identification DIDs never enter the
  engine-data pool. identity reply is logged as `[VEH_DECODE]` (decoded text plus `RAW=[...]`
  bytes; VIN additionally split into WMI/brand/VDS/year/plant/serial).
- After identity, `[PROFILE]` lists the VIN-derived brand and candidate profiles.
  The engine candidate pool is selected by brand rather than filtered by fuel;
  an unanswered identity route does not remove its automatic DID candidates.
  BMW has an N63 DME candidate even when F197 is unavailable; N47 local-ID
  descriptors are retained but are not part of automatic `0x22` discovery.
- Round 1 probes source-backed candidates on an allowed 11-bit engine route,
  including raw-only BMW local identifiers and the Audi A6 MD1 profile;
  discovery is disabled when the VIN brand is unknown or the route is 29-bit. An untested
  candidate is excluded for the current pool after one timeout or a hard NRC.
  Supported candidates back off after a timeout. PIDs and DIDs share the existing
  scheduler. Positive replies are decoded and displayed with the selected candidate
  formula when the payload matches; otherwise raw bytes are shown.
- `d` and `v` scans remain explicit user actions; automatic profile-DID polling
  pauses while a `d` scan runs. The recent BMW support added extended-address
  ISO-TP address-byte handling, explicit 11-bit CAN response filters and separate
  DME/EGS scan phases in `obd_client`; it does not switch the selected bitrate or
  CAN ID width.
- Same-service/DID requests are deduplicated; brand ordering does not establish
  which profile's formula applies. The selected candidate's displayed value is
  not proof that its formula applies to the connected ECU.

- Profile logging: `[PROFILE]` prints `ENGINE_FAMILY` (F197 engine code lookup in
  `did_profile_engine_family`, codes unverified) and the pool size instead of the full
  candidate list. The family is a label only and does not narrow the pool yet.
- `[DID_OUT_OF_PROFILE]` is logged when a manual `d` scan gets a positive reply for a
  DID that is not in the active poll set, to find DIDs that must join the profile.
- Community profile `vag-engine-community` (38 cross-model DIDs, see
  `UDS_DID_CATALOG.md`) is last in the VAG pool.
- BMW temperature candidates now present in source: N63 DME `22 582E`
  (signed 16-bit BE × 0.01 °C), EGS `22 DA12` (unsigned 16-bit BE − 48 °C),
  and EGS local identifier `21 0A` (unsigned byte − 55 °C). BMW DME/EGS
  attempts use preconfigured enhanced-address routes (`6F1`/address `12` to
  `612`, and `6F1`/address `18` to `618`) on an already selected 11-bit,
  500-kbit/s link. The routes are not selected from VIN/brand or a prior
  response from those BMW ECU IDs.
- Pending: broader BMW gasoline/diesel model-year coverage and hardware
  validation of the new BMW ISO-TP routes/candidate decoders; NVS persistence
  of discovery; manual model selection.

## Scope and limits

- The implementation is validated for the supported CAN combinations used by the
  tested vehicles: 250/500 kbit/s and 11-/29-bit identifiers.
- This is not a universal detector for every CAN transport, every ECU family,
  or every OEM-specific parameter set.
- Custom OEM DIDs remain opt-in and raw unless a model-specific decoder is
  explicitly implemented and documented. Unknown or unsupported standard PIDs
  are logged and excluded; they are never inferred or invented.
- The supported-PID catalog is intentionally limited to scalar values with a
  verified decoding path. Bitfield, packed multi-sensor, and other non-scalar
  identifiers remain explicit unsupported entries unless they are implemented
  and validated with a real ECU response.
