# Standard Mode 01 parameter catalog

The firmware requests a PID only after an ECU reports it in its Mode 01
support bitmap and a decoder is present in the catalog below. Bitmap support
does not guarantee that a value is available in every ECU operating state.
Refresh periods are scheduler targets, not guaranteed rates; the oldest-due
scheduler may defer a PID when the bus or ECU cannot keep up. On an active
dashboard, visible PIDs and coolant/oil/voltage header PIDs are eligible. The
five visible page metrics share a priority class across PID and DID requests;
header PIDs are auxiliary and do not outrank them. Off-page PIDs are not polled.
Values expire two seconds after their listed target interval. When the page
changes, newly visible PIDs become eligible immediately; they can remain stale
until a new reply arrives. For example, fuel level has a 30-second target and
becomes stale after 32 seconds without a valid reply. A failed request retains
the last valid PID only until that original expiry. Persistent communication
failures remain visible on the dashboard and individual failures remain in the
log. The project log set in
[../test_logs](../test_logs) contains live traffic for some catalog entries;
the newly added `73`, `77`, `84` and `A4` decoders have not yet been validated
against vehicle traffic.

Mode 01 latency and timeout measurements are diagnostic telemetry only. They
do not disable DID discovery, suppress visible DIDs, or reduce request
frequency.

Active diagnostic polling inserts a configurable 5-100 ms application gap
(default 20 ms) after each completed request. Mode 01 response timeout adapts
to measured latency within 200-600 ms, with a temporary timeout floor after a
timeout. A late valid response from a previously known source ECU can refresh
its own PID for up to one second, but cannot complete a different PID's
outstanding request. These timing controls affect request cadence, not the
target intervals listed below.

The table lists internal units; kPa values are displayed as bar on the TFT.

| PID | Parameter | Unit | Bytes | Conversion | Target |
| --- | --- | --- | ---: | --- | ---: |
| `04` | Calculated engine load | % | 1 | `100*A/255` | 250 ms |
| `05` | Engine coolant temperature | deg C | 1 | `A-40` | 2000 ms |
| `06` | Short-term fuel trim, Bank 1 | % | 1 | `(A-128)*100/128` | 1000 ms |
| `07` | Long-term fuel trim, Bank 1 | % | 1 | `(A-128)*100/128` | 5000 ms |
| `08` | Short-term fuel trim, Bank 2 | % | 1 | `(A-128)*100/128` | 1000 ms |
| `09` | Long-term fuel trim, Bank 2 | % | 1 | `(A-128)*100/128` | 5000 ms |
| `0A` | Fuel pressure | kPa | 1 | `3*A` | 1000 ms |
| `0B` | Intake manifold absolute pressure | kPa | 1 | `A` | 250 ms |
| `0C` | Engine speed | rpm | 2 | `(256*A+B)/4` | 100 ms |
| `0D` | Vehicle speed | km/h | 1 | `A` | 250 ms |
| `0E` | Ignition timing advance | deg | 1 | `A/2-64` | 500 ms |
| `0F` | Intake air temperature | deg C | 1 | `A-40` | 1000 ms |
| `10` | Mass air flow | g/s | 2 | `(256*A+B)/100` | 500 ms |
| `11` | Throttle position | % | 1 | `100*A/255` | 250 ms |
| `21` | Distance with MIL on | km | 2 | `256*A+B` | 5000 ms |
| `22` | Fuel rail pressure, relative to manifold vacuum | kPa | 2 | `0.079*(256*A+B)` | 1000 ms |
| `23` | Fuel rail gauge pressure | kPa | 2 | `10*(256*A+B)` | 1000 ms |
| `24`-`2B` | Wideband lambda, sensors 1-8 (voltage type) | lambda | 4 | `2*(256*A+B)/65536`; secondary `8*(256*C+D)/65536` V | 500 ms |
| `2C` | Commanded EGR | % | 1 | `100*A/255` | 1000 ms |
| `2D` | EGR error | % | 1 | `(A-128)*100/128` | 1000 ms |
| `2E` | Evaporative purge | % | 1 | `100*A/255` | 1000 ms |
| `2F` | Fuel tank level input | % | 1 | `100*A/255` | 30000 ms |
| `34`-`3B` | Wideband lambda, sensors 1-8 (current type) | lambda | 4 | `2*(256*A+B)/65536`; secondary `(256*C+D)/256-128` mA | 500 ms |
| `3C`-`3F` | Catalyst temperature (B1S1, B2S1, B1S2, B2S2) | deg C | 2 | `(256*A+B)/10-40` | 5000 ms |
| `42` | Control module voltage | V | 2 | `(256*A+B)/1000` | 2000 ms |
| `43` | Absolute engine load | % | 2 | `100*(256*A+B)/255` | 500 ms |
| `44` | Commanded equivalence ratio | ratio | 2 | `2*(256*A+B)/65536` | 1000 ms |
| `45` | Relative throttle position | % | 1 | `100*A/255` | 500 ms |
| `46` | Ambient air temperature | deg C | 1 | `A-40` | 30000 ms |
| `47`-`48` | Absolute throttle position B-C | % | 1 | `100*A/255` | 500 ms |
| `49`, `4B` | Accelerator pedal position D, F | % | 1 | `100*A/255` | 250 ms |
| `4C` | Commanded throttle actuator | % | 1 | `100*A/255` | 500 ms |
| `52` | Ethanol fuel percentage | % | 1 | `100*A/255` | 30000 ms |
| `53` | Absolute evaporative pressure | kPa | 2 | `(256*A+B)/200` | 5000 ms |
| `5A` | Relative accelerator pedal position | % | 1 | `100*A/255` | 500 ms |
| `5C` | Engine oil temperature | deg C | 1 | `A-40` | 2000 ms |
| `5D` | Fuel injection timing | deg | 2 | `(256*A+B)/128-210` | 1000 ms |
| `5E` | Engine fuel rate | L/h | 2 | `0.05*(256*A+B)` | 1000 ms |
| `62` | Actual engine percent torque | % | 1 | `A-125` | 250 ms |
| `63` | Engine reference torque | Nm | 2 | `256*A+B` | 30000 ms |
| `6D` | Fuel rail pressure A control (shown: actual; secondary: commanded) | kPa | 11 | flags `A`; commanded `10*(256*B+C)`, actual `10*(256*D+E)` | 500 ms |
| `70` | Boost pressure A control (shown: actual; secondary: commanded) | kPa | 10 | flags `A`; commanded `(256*B+C)/32`, actual `(256*D+E)/32` | 250 ms |
| `73` | Exhaust pressure, banks 1 and 2 | kPa | 5 | flags `A0/A1`; B1 `(256*B+C)/100`, B2 `(256*D+E)/100` | 1000 ms |
| `74` | Turbocharger RPM | rpm | 2 | `(256*A+B)/4` | 1000 ms |
| `77` | Charge air cooler temperature (hottest present sensor) | deg C | 5 | sensor flags `A0..A3`; `B..E - 40` per sensor | 1000 ms |
| `78`-`79` | EGT bank 1 / bank 2 (hottest present sensor) | deg C | 9 | sensor flags `A0..A3`; `(256*x+y)/10-40` per sensor | 500 ms |
| `84` | Intake manifold surface temperature | deg C | 1 | `A-40` | 2000 ms |
| `A1` | Driver demand engine torque | % | 1 | `A-125` | 250 ms |
| `A2` | Actual engine torque | % | 1 | `A-125` | 250 ms |
| `A3` | Engine reference torque | Nm | 2 | `256*A+B` | 30000 ms |
| `A4` | Transmission actual gear ratio | ratio | 4 | `A1` must be set; `(256*C+D)/1000` | 500 ms |
| `A6` | Odometer | km | 4 | `(A*2^24+B*2^16+C*256+D)/10` | 30000 ms |

`A` onward are response data bytes after the positive response service
and PID; multi-byte values are big-endian. Exact response length and decoded
physical range are checked before a value is marked valid. The catalog is a
scalar numeric UI: standardized bitfield, enumerated, packed multi-sensor,
and other non-scalar PIDs without an appropriate decoder are intentionally
not queried or shown. When an ECU bitmap reports one of those PIDs, firmware
logs that its decoder is not implemented.

For EGT PIDs `78` and `79`, the log includes raw bytes even if decoding fails
or another ECU supplies the displayed value. The gear-ratio formula follows
[the Mode 01 PID table](https://en.wikipedia.org/wiki/OBD-II_PIDs#Service_01).
The dashboard displays PID and DID values catalogued in kPa in bar
(`kPa / 100`), including commanded values. Internal values, ranges and warning
thresholds remain in kPa.
For `73`, the main value is B1 when supported, otherwise B2; a supported B2
is also displayed as a secondary value when both are available. Both are shown
in bar to four decimal places. The byte layout and kPa scale follow
[AndrOBD's PID definitions](https://github.com/fr3ts0n/AndrOBD/blob/d50c4b415f178281ae4a55219bec11f307220c52/library/src/main/java/com/fr3ts0n/ecu/prot/obd/res/pids.csv),
[conversion table](https://github.com/fr3ts0n/AndrOBD/blob/d50c4b415f178281ae4a55219bec11f307220c52/library/src/main/java/com/fr3ts0n/ecu/prot/obd/res/conversions.csv),
and [CANgauge](https://github.com/alex-jegers/CANgauge-core/blob/80d8872e2af155ed624a9a08cf1d6f44a7e32f6b/cg/system/can/can_obd_def.c).
The `77` layout is corroborated by [AndrOBD](https://github.com/fr3ts0n/AndrOBD/blob/d50c4b415f178281ae4a55219bec11f307220c52/library/src/main/java/com/fr3ts0n/ecu/prot/obd/res/pids.csv)
and [CANgauge](https://github.com/alex-jegers/CANgauge-core/blob/80d8872e2af155ed624a9a08cf1d6f44a7e32f6b/cg/system/can/can_obd_def.c);
`84` is also described by [espcomponents](https://github.com/eigger/espcomponents/blob/ab4d8f39ecbf51f795971db831ba4f2d5e40d51e/components/ble_elm327/README.md).

The supported-PID bitmap pages use their standard continuation bit to discover
the next page. Only the catalog entries supported by at least one discovered
ECU are shown and scheduled. For example, the `ecu_sim` ECU advertises and
answers `04`, `05`, `0B`, `0C`, `0D`, `0F`, and `11`.

## OEM DIDs

After the identity sequence and bitmap discovery, VEH requests supported Mode 01
PIDs `51` (fuel type) and `1C` (OBD standards) once each from the engine ECU.
Both are logged, not displayed or periodically polled. Missing support,
invalid replies and timeouts are logged; an unknown fuel keeps the original
brand pool. Fuel codes `01`, `09`, `11` select gasoline and `04`, `13`, `17`
select diesel; other codes retain the brand pool. The complete code names
follow [FuelTypeCoding](https://docs.rs/automotive_diag/latest/automotive_diag/obd2/enum.FuelTypeCoding.html).
Currently only the BMW N47 diesel and N63 gasoline catalog profiles are
classified by fuel. VAG and other unclassified candidates remain in the
brand pool rather than being filtered on an unverified assumption.

After vehicle identification, the firmware automatically probes permitted
engine DID candidates for the VIN brand. A positive response does not prove
that a candidate's meaning or formula matches the particular ECU. See
[UDS_DID_CATALOG.md](UDS_DID_CATALOG.md) for the catalog, restrictions and
validation status. Automatic transmission discovery also uses the available
VW, Audi, SEAT, Skoda and BMW candidate profiles. The Skoda TCU profile
currently contains only a subset of the public signalset. Transmission
readings marked `TCU?` are unverified candidates. TCU `22 2104` assumes
`unsigned byte - 40` for a one-byte payload and signed little-endian direct
Celsius for a two-byte payload. Other ambiguous formats remain raw. Neither
assumption is confirmed protection data without vehicle-specific verification.
