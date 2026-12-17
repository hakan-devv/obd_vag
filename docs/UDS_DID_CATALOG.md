# UDS OEM DID Catalog and Field-Safety Rules

## Scope

This catalog contains model-specific diagnostic candidates; it is not a universal brand-wide DID map. Every record retains its profile, source URL, payload layout, conversion, unit, and evidence level.

Automatic discovery probes source-backed, manually permitted engine and transmission candidates in the VIN-derived brand pools on allowed 11-bit routes. BMW's engine pool also contains `0x2C 0x10` candidates. It is disabled if the VIN brand is unknown or the selected route uses 29-bit identifiers. Engine responses retain their existing candidate decoding; undecodable payloads are shown as raw, except oil candidates which are kept out of the metric pages.

For automatic polling, decoded engine-oil temperature candidates outside -20 to 215 °C, cylinder-head `1065` outside -40 to 300 °C, `16EE` duty outside -100 to 100%, `1047` engine torque outside -100 to 5000 Nm, and `11C8` low-pressure fuel pressure outside 0 to 2000 kPa are treated as `OUT OF RANGE`; the log retains the decoded number and raw payload as `IMPLAUSIBLE`. Other DIDs display `--` for these samples; oil candidates are never displayed as cards. These are plausibility filters, not manufacturer specifications or evidence that an in-range value is the right signal. Values beyond these limits will not appear as numerical readings even in an extreme operating condition.

For `1047`, the Audi A6 MD1 source defines unsigned big-endian `/10 Nm`, while the community VAG candidate uses signed big-endian `/10 Nm`. Both remain unchanged; automatic discovery deduplicates the request and currently chooses the first brand-pool descriptor, not a verified ECU-specific formula. The broad -100 to 5000 Nm display filter rejects the observed `EE 00` and `FA 00` examples for both interpretations. It permits modest negative torque (e.g. engine braking), but can suppress real readings outside the range, including tuned vehicles, and cannot identify incorrect values that fall inside it. A correct value or formula for a particular ECU needs independent verification.

Supported PID `5C` owns the oil header even when stale. Otherwise, discovery probes oil DIDs in priority order, selecting the first successfully decoded sample in the oil range. Other oil DIDs are still probed once as part of brand discovery but are not shown or repeatedly polled after selection. If no candidate was selected, positive and not-ready candidates can be retried in the background. The selected DID remains fixed for the connection; a stale, not-ready, or out-of-range reading shows `--`, without switching candidates. Its later valid reading can recover. An unsupported response can still exclude the selected DID. Resetting the connection clears selection. The `[OIL_SOURCE]` log identifies the selected DID; neither priority nor plausibility verifies it against the actual sensor.

Transmission pools include all catalogued VW, Audi, SEAT, Skoda or BMW TCU profiles for the detected brand, without filtering by model year or fuel. The Skoda catalog currently includes only `2104`, `704E`, `38BF`, and `1118` from its larger [generic signalset](https://raw.githubusercontent.com/OBDb/Skoda/main/signalsets/v3/default.json); it does not claim complete Skoda DID coverage. BMW EGS requires the configured 11-bit 500-kbit/s enhanced-addressing route. The configured route is only a candidate, not proof that a TCU exists. Discovery alternates untested engine and TCU candidates while retaining the shared transaction slot and PID/refresh scheduling. If the TCU route has not responded after three timeouts, remaining TCU candidates are skipped until connection/identity reset; their support is unknown, not rejected. A positive or negative response before that limit confirms only that the route responded and retries earlier skipped candidates.

The TFT identifies transmission entries as `TCU?` and the log marks numeric results `POSITIVE_CANDIDATE`. For TCU `22 2104`, automatic polling assumes `unsigned byte - 40 °C` for exactly one data byte or signed little-endian direct °C for exactly two data bytes. The display labels these `ATF temp (A-40?)` or `ATF temp (S16LE?)`; the log records the selected `FORMULA=ASSUMED_...` and raw bytes. These assumptions are not verified vehicle readings: some source profiles specify signed-byte direct Celsius, and payload length alone does not establish a parameter's format. Other conflicting payloads, including VW/Skoda `1118`, remain raw with `AMBIGUOUS=YES`. Identifiers include ECU role and service so engine, TCU and different services cannot overwrite one another. A response alone cannot establish the correct interpretation or support a vehicle-protection decision.

Identity collection first requests the VIN using `22 F1 90`; if unavailable, it requests `09 02` and uses ISO-TP to assemble the VIN. The Mode 09 response payload is logged in hexadecimal, including invalid VIN bytes; these logs can contain the vehicle's VIN. The remaining identity requests alternate with supported Mode 01 PID polling after bitmap discovery. Three consecutive identity `0x22` response timeouts pause further automatic `0x22` probing on that ECU route for the current connection; a response resets the timeout count. Transmission and transport errors are not counted as silence. This is not a determination that the vehicle lacks UDS, and does not suppress other ECU routes, services, or the manual scan.

If `22 F1 90` does not yield a VIN on the primary route, automatic identity checks other allowed physical engine/transmission routes only when that ECU's Mode 01 PID `0x00` bitmap has been observed. It tries `09 02` only after those known OBD responder routes have been checked.

The current identity match is not a verified ECU fingerprint. A positive response, and the displayed decoded value, do not prove that the selected candidate's meaning or formula applies to the vehicle. Different profiles may assign different formulas to the same DID.

Manual `d` probes use the declared service: `22 DID_H DID_L`, `21 localID`, or BMW DDE7 `2C 10 localID_H localID_L`. The broad scan includes catalog candidates regardless of profile, excludes the VEH identity profile, and retains ECU-role and allowed-route checks. `0x2C` is probed only when the VIN identifies BMW; BMW enhanced-addressing phases are also restricted to known BMW VINs. The latter is not assumed to be a generic read-only UDS operation. No write, reset, security access, routine, or actuator operation is added by brand discovery.

## CAN route and safety invariant

The DID layer **inherits** the CAN link already selected and verified by the existing discovery/Mode 01 path. It does not call discovery, reconfigure the TWAI controller, change bitrate, switch 11/29-bit ID format, or change CAN operating mode. BMW enhanced-addressing channels are only initialized on an already selected 11-bit, 500-kbit/s link; they do not trigger a configuration switch.

Before a DID request is permitted, all of the following must be true:

1. The existing discovery path has moved the controller from Listen-Only to Normal only after observing live frames and a valid `41 00` OBD supported-PID response.
2. `s_can_link_verified` is true.
3. Standard OBD responder channels are derived from an observed physical ECU response ID on that same selected bus configuration. The BMW enhanced DME/EGS channels are fixed, explicitly allow-listed request/response pairs configured only for an already selected 11-bit, 500-kbit/s link; they are not inferred from an observed BMW ECU response or VIN.
4. The current configured ID width matches the route.
5. The physical TX/RX pair is allow-listed.
6. CAN discovery has locked a verified bus after a valid OBD `41 00` response on that bus. This does not mean each separately configured BMW DME/EGS route has replied to `01 00`.
7. No other OBD/UDS transaction is outstanding.

Address pairing used by the current code:

- 11-bit: response `7E8` maps to physical request `7E0`; `7E9` maps to `7E1`; subsequent OBD response IDs use the same offset.
- BMW enhanced 11-bit candidates: `6F1` request with target-address byte `12` to DME response `612`, or target-address byte `18` to EGS response `618`; both responses use address byte `F1`. These are explicit, separately allow-listed routes, not a generic `610–61F` transmit permission.
- 29-bit: for an observed physical reply such as `18DAF110`, the paired request is derived as `18DA10F1`. The actual observed ECU address is retained; the code does not force a universal ECU target address.

If no valid `41 00` verification has occurred, a UDS request is rejected. Arbitrary ISO-TP First Frames are not passed into the transport before link verification, because ISO-TP would otherwise transmit a Flow Control frame. The `0x22` layer never tries another bitrate or another identifier width. The live TWAI bitrate and identifier-width configuration is re-read and compared with the discovery lock before VIN/DID requests; a mismatch aborts the diagnostic operation rather than reconfiguring the controller.

Mode 01 and UDS share one diagnostic transaction slot. The five active-page PID
and DID metrics use a single tagged focus list. Page metrics outrank auxiliary
coolant/oil/voltage headers and background refreshes; when both page PIDs and
DIDs are due, the scheduler alternates them. Newly visible page metrics become
due immediately. During discovery, the next untested candidate is sent after
at most two other successful requests so the pass cannot be starved.

## Catalog size

The manual `d` scanner queue capacity is 512 requests per ECU phase; exceeding it fails explicitly rather than silently truncating the scan. Duplicate service/subfunction/identifier requests are sent once per ECU role. The combined automatic engine and TCU pool is capped at 320 entries and logs a warning if it reaches capacity. Automatic discovery prioritizes visible untested candidates, then probes background candidates in pool order; a negative unsupported response excludes it and a timeout skips it for that pass. The first unanswered TCU route probe skips the remaining candidates on that route. Already-supported requests back off and retry during and after discovery. Poll intervals are targets, not guarantees: a large pool or slow ECU can still make a value stale.

Automatic DID timing uses an explicit profile/service/DID table; an explicitly configured descriptor interval takes precedence. Examples are boost, oil/fuel pressure and engine torque at 1 s; selected oil, coolant, exhaust and transmission-temperature candidates at 2 s; unclassified candidates at 5 s; and selected fuel/oil levels, ambient pressure and calibration/adaptation values at 30 s. The selected descriptor determines timing, not the DID number alone. A DID reading becomes stale after `max(8 s, min(5 * interval + 3 s, interval + 15 s))`: for example, 1 s → 8 s and 30 s → 45 s. The timestamp is the last actual reading, not the scheduled time. These targets do not certify a candidate's meaning or decoding, or ensure the ECU can sustain the requested rate. When demand exceeds the shared PID/DID transaction capacity, genuine stale readings remain visible.

Automatic discovery probes eligible candidates while interleaving page-priority
PID/DID requests; an untested visible DID is selected before background
candidates. Supported visible DIDs remain eligible for refresh during discovery.
At most two other successful requests are interleaved before the next untested
probe. After discovery, page metrics continue to outrank
auxiliary and background work, while background DID polling progresses without
a Mode 01-turn quota. Mode 01 latency and timeout measurements are telemetry
only and cannot pause discovery or lower page priority. The explicitly
requested manual `d` broad scan continues to disable Mode 01 polling while it
runs. Hidden readings retain their freshness limits and may appear stale when
their page is opened until refreshed. This focus policy does not change
decoding or make an unverified candidate safe for vehicle protection decisions.

An already-supported DID that times out is retried after 0.5 s, then 1, 2, 4 and at most 5 s on consecutive timeouts; a positive response resets the backoff. An untested DID still follows the discovery timeout rule above.

The Audi pool includes 38 identifiers absent from the existing catalog, from the [VorsprungLogger Audi A6 Allroad 3.0 TDI MD1 table](https://github.com/tfindlay-au/VorsprungLogger/blob/f9e3e4db60da5d5ea04a6eb9a2ae65a0ecc3e3ce/include/uds_dids.h). Its author reports vehicle testing on ECU `4G2 907 311 B`, route `7E0`/`7E8`; that does not verify other Audi or VAG vehicles. DID `0x1149` (`U16_BE`, unscaled hPa) is also exposed through the shared non-BMW VAG engine candidate pool at the user's request; this broader inclusion does not establish that other ECUs implement it or use the same meaning. Formulae are source-backed candidates, not confirmed for the current vehicle. The [BSD notice](licenses/VorsprungLogger.txt) must accompany binary distributions using this material.

BMW automatic discovery currently uses the existing `6F1`/`612` DME route and its existing N63 `0x582E` candidate; it is not a comprehensive BMW DID map. In particular, an independent [BMW F10 N55 field report](https://github.com/cheeseprince/obd-gauge-cluster/blob/cae85447f7c7e6b0cbf8f6ba4541920b72c5f380/docs/BMW-STATUS.md) reports `0x4402` and `0x4408` via functional `7DF`, while physical `7E0` and `6F1` were silent on that vehicle. Those functional-route DIDs are not added to the physical-route pool. The current automatic scheduler has no functional-request/multiple-responder handling and does not discover the EGS route.

## Evidence levels

- `SOURCE_BACKED`: a DID, payload layout, and formula are present in the cited vehicle parameter source. This does **not** mean it has been tested on the user's car. Entries whose source labels a year as “In testing” remain candidates.
- `SAMPLE_CONFIRMED`: a concrete sample response/formula is published for one or more model years. This is still not the same as vehicle verification on the user's ECU.
- `VEHICLE_VERIFIED`: reserved for evidence captured on the actual target ECU and confirmed by its fingerprint. No current catalog row is marked this level.
- `EXPERIMENTAL`: used for custom Haldex research records, which are not active in the normal OBD/UDS scanner.

A missing unit is kept as `raw`; no pressure/temperature/torque unit is guessed from a multiplier alone. Lambda remains a lambda ratio and is not relabelled as AFR without a known fuel stoichiometric ratio.

## Target parameter mapping

| Desired measurement | Current model-specific candidates | Important limit |
|---|---|---|
| Knock retard | VW Up `10E6`, `10E5`; Touareg cylinders 3/5 `13F4`, `13F6` (`u8 × 3/8 − 48°`) | Several vehicle-year entries are marked testing. Do not confuse with knock-sensor voltage/raw-signal DIDs such as Up `1126`/`1127` or Touareg `13FC`/`13FA`/`13F9`/`13FD`. |
| Transmission oil temperature | VAG TCU `2104` (profile-specific variants); Tiguan/Tarraco `704E` | `2104` has conflicting source-backed byte formats and is emitted as labelled decoder candidates. `704E` is calculated ATF, `u8 - 50 °C`. Jetta `704F` is lifetime maximum, not live ATF temperature. |
| Engine oil pressure | VW Up `177D`, `381D` actual signed 16-bit `/10 kPa`; `1503` alternate `/416 psi`; `4F70` and `25CF` targets `/10 kPa` | Model/ECU-specific; target and actual are distinct. |
| Low-pressure fuel-line pressure | VW Up `2025` actual `u16/1000 bar`; `2932` specified `u16/1000 bar`; `1AB8` actual alternate signed `/10 kPa`; `11CE` commanded `/10 kPa` | Do not mix commanded and actual values. |
| Boost actuator / N75-like duty | Up `11A3` commanded regulation %, `16EE` / `1219` actuator/regulation duty; Jetta `16EE`; Taigo `1219`; Ateca `1108`, `3EA9` and related valve feedback/position/voltage DIDs `3D01`, `3D77`, `39A3`, `3EAC`, `16EC`, `16ED`, `29C7` | These are model-specific boost regulation, actuator or sensor values, not one universal “N75” DID. Up `39FF` is a bypass-valve activation signal, not N75 duty. |
| Haldex lock percentage | OpenHaldex-Edge custom protocol references | Not a stock generic OBD UDS DID. The current normal OBD DID scanner cannot send on the custom `70F→779` route. `FDA2` write/control is not catalogued or sent. |
| Engine oil temperature | Up `10A7`, `11BD` (`(A×256+B)/100 °C`); Touareg `11BE` (`U16_BE/10−273.1 °C`); Jetta `20A1`; Taigo `201A`, `179E`, `202F`, `40D5`; Touareg `10E6` | The header uses supported Mode 01 PID `5C` first; if supported but stale it shows `--`, not a DID. Otherwise Skoda probes `11BE`, `11BD`, `202F`, then the other named candidates; VW probes `11BD`, `11BE`, `202F`, then the other named candidates. Other brands retain their existing priority. The first decoded plausible result is fixed for that connection. A plausible value or priority does not prove its meaning. `10E6` means Up knock retard versus Touareg oil temperature; profile separation is mandatory. |
| Lambda | Up `10D5`; Seat Mii `15D4` | Lambda ratio only; no automatic AFR conversion. |
| Injection duration | Up `15E7`, `128C`, `2003`, `10D3`, `10DE`; Jetta `128C`, `2003`; Touareg `14CF`, `14CC` plus injector rail-pressure calibration points | Different data widths/scales, so profile+length matter. Calibration-point signals are not a direct current injection-duration measurement. |
| Injection timing / auxiliary air and environmental values | VW Up `12C8`, `12C7` pilot injection start angles; `14D1`, `121A` pilot injection duration; `121D`, `1631` pilot-injection activation/start; `121B`, `1131` post-injection timing; `081A`, `081B`, `205D`, `20C0` post-injection quantity/duration records. Up `121C` air filling (`u16 × 11719/500000`, range 0–100%); `11B8` air leakage raw; `11EE` pressure-before-throttle raw; `10CA`/`12B0` longitudinal acceleration (`s16/1000`); `F41F` engine runtime (seconds), `F446` ambient temperature (`u8−40 °C`). | These expand the manual candidate set beyond the 12 headline parameters. Raw units remain raw where the source does not establish a physical unit. All are model-specific and not vehicle-verified. |
| Boost pressure target/actual | Audi A6 `1149` specified charge pressure (`U16_BE` hPa; also included in the non-BMW VAG engine candidate pool); Up `11F0` actual bar, `111E` actual raw; Jetta `1118` target, `111E` actual raw and `11F0` model-specific raw; Taigo `1118` target, `111E` actual raw, `1057` actual bar; Ateca `2029` target raw and `1057` actual bar | DID `11F0` has different profile-specific meanings/scales in Up vs Jetta; never decode without the exact descriptor. `1149`'s wider profile inclusion is requested, not vehicle-verified. Raw values remain raw when the source does not state a physical pressure unit. |
| Engine torque-related values | VW Up `1010`, `2002`, `437C` (signed 16-bit `/10 Nm`, testing candidates); Up `209C` engine drag torque (`u16/10 Nm`), `2929` adaptation of loss torque (`s16/10 Nm`), `108F` torque limit (`s16/10 Nm`), `203F` and `20A0` torque limits (`u16/10 Nm`), `2122` torque-loss adaptation (`s16/10 Nm`); `147F` is **drive-motor torque** (`s16/3 Nm`), not combustion-engine torque. Jetta `11E0` commanded crankshaft torque (signed `/10 Nm`; published example decodes to an implausible 1978.5 Nm, so candidate only), `29D4`/`4380` driver torque requests (`u16/10 Nm`), `5847`/`5849`/`584B` per-cylinder internal torque | Commanded/requested torque, engine drag/loss/limits, electric drive-motor torque and per-cylinder internal torque are not the same as measured total delivered combustion-engine torque. Jetta TCU `1010` is converter-loss torque. |
| Injector deviations / calibration | Up `2046`, `2048`, `2049` quantity deviation × `0.00036623`; `204A` alternate cylinder-2 quantity deviation `/100`; `2000`, `207B`, `21C1`, `2100`, `2101` injector-time deviations (signed raw). Touareg `10FF`, `1105`, `1100`, `1104` signed `/100` samples and `1106`/`1107` testing alternatives. | `10FF`, `1105`, `1100`, `1104` use `mg/str` per user information; the linked source lists `raw`, so the unit still needs independent validation. Other entries retain their documented units. `10D0`–`10E1` calibration-point values are signed `/20000 ms`, with model/point-specific IDs. |

## TCU transmission-temperature research review

The V2 workbook was rechecked against public signal datasets and live-capture code. VCDS/ODIS measuring-block numbers and IDE labels are scanner-level measurement identifiers, not `0x22` DIDs; they must not be sent as guessed requests such as `22 00 19` or `22 00 24`. The manual `d` sweep includes source-backed TCU requests on the configured `7E1`→`7E9` route, followed by BMW-specific DME/EGS phases only when the current 11-bit, 500-kbit/s configuration supports their separately configured addressing. Each unique request is sent once per matching ECU role; response bytes are decoded against applicable catalog candidates, and every interpretation is logged as unverified. Automatic candidate polling follows the separate brand and ambiguity rules above.

The sources establish that temperature values are available through gearbox-specific diagnostics, but the access method and signal meaning vary:

- Ross-Tech documents 02E/DQ250 fluid temperature through measuring group 019, and 0AM/DQ200 service procedures refer to group 011.1 / G510. Its 0BH/0BT page also references a control-module-temperature measuring value. These sources establish scanner-level availability and service context, not a raw DID or universal byte formula.
- The workbook identifies `IDE00024` as a DQ381 ATF-temperature measuring-value label, but does not provide the underlying raw UDS DID or response bytes.
- Main gearbox oil/ATF temperature, clutch-oil temperature, and mechatronic/control-unit temperature must remain separate signals. The exact sensor meaning requires the matching gearbox family and TCU software/ASAM data.
- OBDb identifies `22 2104` on physical TCU route `7E1`→`7E9` across multiple vehicle signalsets, but the payload is not universal. The catalog records 15 model/profile candidates: unsigned byte minus 40 °C (VW Touareg/Taos, Audi Q7/Q8/A3, SEAT Leon, Skoda); signed byte direct °C (VW Polo, Audi SQ2, SEAT Ibiza/Arona, Skoda); and signed little-endian 16-bit direct °C (VW Tiguan, Audi Q3, SEAT Tarraco). In manual `d` the request is queued once, then each candidate formula is evaluated and explicitly logged as `CANDIDATE_NOT_VEHICLE_VERIFIED`. Automatic brand polling assumes `u8 - 40 °C` for one data byte and `s16 little-endian` direct °C for two data bytes. A positive response alone cannot identify the encoding.
- OBDb defines `22 704E` as an 8-bit calculated transmission-fluid-temperature value with offset −50 °C for VW Tiguan, SEAT Tarraco, and SEAT Leon signalsets. It is not necessarily the direct G93 reading. These are catalogued as model-specific candidates. Jetta `704F` remains the distinct lifetime-maximum value. SEAT Leon also defines `22 38BF` as a separate signed 16-bit big-endian direct-Celsius "transmission fluid temperature 2" channel; it is not assumed to be the primary ATF sensor.
- These records cover only models/years represented by those source signalsets; they do not prove support for every Audi, VW, SEAT, or Škoda model. No common manual-gearbox oil-temperature DID was found: many manual transmissions have no TCU, and no sensor/DID should be assumed without ECU-specific evidence.
- BMW's N63 DME parameter table lists `0x582E` as modeled 8HP converter-outlet transmission-oil temperature, signed 16-bit, factor `0.01 °C`. It is queued only on a separate BMW DME route: `6F1` with target byte `12`, response CAN ID `612` with target byte `F1`. The route is preconfigured for the matching bus settings; VIN/brand or a prior response from `612` does not gate the attempt. The transport supports and compiles tests for ISO-TP address-byte single- and multi-frame traffic, but those new tests have not been run on vehicle hardware. This is an N63-specific modeled value, not evidence for all BMW gasoline/diesel engines, gearboxes, or years.
- BMW OBDb signalsets provide additional EGS candidates: `22 DA12` on `6F1`/address `18`→`618`/address `F1`, decoded as unsigned big-endian 16-bit minus `48 °C`; and legacy local identifier `21 0A`, decoded as unsigned byte minus `55 °C`. They are manually swept on a distinct EGS channel, and the same request is sent once before candidate interpretation. OBDb coverage includes selected 1/2/3/4/5/7 Series, X, M, i8, and Z4 records with model/year filters that differ; it is not universal BMW coverage. The legacy `21 0A` candidate is listed only for selected older 3-Series and X3 records. No verified universal BMW manual-transmission oil-temperature query or broad diesel coverage was found.

Existing TCU temperature-related catalog entries are not a substitute for an unverified live ATF DID:

| Existing entry | Catalog meaning | Limitation |
|---|---|---|
| Jetta TCU `704F` | Lifetime maximum ATF temperature (`u8 - 50 °C`) | Historical maximum, not the current live temperature. |
| Jetta TCU `51A6` | Auxiliary hydraulic-pump internal temperature | Not the main ATF sensor. |
| Jetta TCU `028D`, `0301` | TCU/control-module temperature variants | Do not label as ATF. |
| Jetta TCU `1118`, `1064`, `1079`, `102B`, `120F`; Taigo TCU `102A`, `18E3` | Clutch temperature, clutch maximum, or calculated clutch temperature | Clutch thermal channels are separate from bulk gearbox oil temperature. |
| Jetta TCU `38B2` | Raw “centrifugal oil temperature code” | No Celsius conversion is documented; keep raw. |
| VAG TCU `2104` | DSG/S-tronic transmission fluid temperature candidates | Manual `d` sends `22 21 04` once; logs candidate formulas (u8−40, s8 direct, s16 little-endian direct) without asserting which applies. |
| VW Tiguan / SEAT Tarraco / SEAT Leon TCU `704E` | Calculated transmission-fluid temperature (`u8 - 50 °C`) | Model-specific candidate; not assumed to be the direct sensor value. |
| SEAT Leon TCU `38BF` | Transmission fluid temperature 2 (signed 16-bit big-endian, direct °C) | Separate candidate channel; not assumed to be the primary ATF sensor. |
| BMW N63 DME `582E` | Modeled 8HP converter-outlet temperature (`s16 BE × 0.01 °C`) | N63-specific modeled value, not universal; read through BMW enhanced addressing. |
| BMW EGS `DA12` | ATF temperature (`u16 BE - 48 °C`) | Selected OBDb models/year filters only; EGS-specific BMW addressing. |
| BMW EGS local identifier `21 0A` | ATF temperature (`u8 - 55 °C`) | Selected older 3-Series/X3 records only; legacy BMW service, not UDS `0x22`. |

Before treating any automatic candidate value as a confirmed HMI temperature, obtain the exact gearbox code and TCU part/software identity, then capture the corresponding diagnostic transaction with a trusted tool or extract the matching ODX/ASAM definition. Evidence must include the physical ECU route, service and identifier, raw response bytes, payload length/endianness, formula, and a temperature trace cross-checked against VCDS/ODIS. A positive response alone does not validate the decoder.

The referenced [OBDb signalsets](https://github.com/OBDb) carry a CC BY-SA 4.0 notice; review its attribution/share-alike requirements and the project's commercial-use notice before distributing a product with those data.

Sources checked: [OBDb VW Tiguan](https://raw.githubusercontent.com/OBDb/Volkswagen-Tiguan/main/signalsets/v3/default.json), [VW Touareg](https://raw.githubusercontent.com/OBDb/Volkswagen-Touareg/main/signalsets/v3/default.json), [VW Taos](https://raw.githubusercontent.com/OBDb/Volkswagen-Taos/main/signalsets/v3/default.json), [Audi Q7](https://raw.githubusercontent.com/OBDb/Audi-Q7/main/signalsets/v3/default.json), [Audi Q8](https://raw.githubusercontent.com/OBDb/Audi-Q8/main/signalsets/v3/default.json), [Audi SQ2](https://raw.githubusercontent.com/OBDb/Audi-SQ2/main/signalsets/v3/default.json), [Audi Q3](https://raw.githubusercontent.com/OBDb/Audi-Q3/main/signalsets/v3/default.json), [SEAT Leon](https://raw.githubusercontent.com/OBDb/Seat-Leon/main/signalsets/v3/default.json), [SEAT Ibiza](https://raw.githubusercontent.com/OBDb/Seat-Ibiza/main/signalsets/v3/default.json), [SEAT Arona](https://raw.githubusercontent.com/OBDb/Seat-Arona/main/signalsets/v3/default.json), and [SEAT Tarraco](https://raw.githubusercontent.com/OBDb/Seat-Tarraco/main/signalsets/v3/default.json). BMW references: [BMW N63 DME parameter list](https://thesecretingredient.neocities.org/bmw/dme/n63/), [BMW enhanced PID addressing description](https://thesecretingredient.neocities.org/bmw/), and [OBDb BMW 3-Series signalset](https://github.com/OBDb/BMW-3-Series/blob/main/signalsets/v3/default.json). Scanner-level references: [Ross-Tech 02E/DQ250 group 019](https://wiki.ross-tech.com/wiki/index.php/6-Speed_Direct_Shift_Gearbox_(DSG/02E)), [0AM/DQ200 group 011.1](https://wiki.ross-tech.com/wiki/index.php/7-Speed_Direct_Shift_Gearbox_(DSG/0AM)), and the [DQ381 IDE00024 procedure reference](https://assets.ecstuning.com/static/web/viewer.html?file=%2Fedoc%2FVWR040301_DQ381_TCM_REPLACEMENT_INFORMATION_v1.1.pdf).

## Duplicate DID semantics

### Cross-model community profile (`vag-engine-community`)

38 engine DIDs from the OBDb community signalsets (the data behind Pelican) were added as profile `vag-engine-community`: per-cylinder timing retard (`200A`–`200D`), oil/coolant/intake/intercooler/EGT/catalyst temperatures, VVT actual/specified (`136E`, `1373`, `136C`, `1371`, `127D`), early-ignition (LSPI) and misfire counters, low-pressure fuel pressure/pump duty, fuel level in litres, oil level and engine torque. Selection rules: the same name and payload format in at least two OBDb vehicle repositories, no conflicting definition elsewhere in those repositories, and an explicit unit/scale. DIDs with an unresolved unit (e.g. `1056` charge pressure, `159F` rail pressure) were left out on purpose. The profile is polled last, so a model-specific entry with the same DID always wins. Everything here is `SOURCE_BACKED`, not vehicle-verified.

Not added: BMW N55/B58 values. The only public source found (kaiwen-z BMW ENET dashboard) reads them with `2C 01 F300` dynamic definitions followed by `22 F300`, which the UDS client does not implement, and its scale factors are partly estimated.

The same numeric DID may mean different values in different ECU/vehicle profiles and even different ECU roles. Examples intentionally kept separate:

- `10E6`: VW Up “Knock retard 2” versus VW Touareg engine-oil temperature.
- `1057`: boost pressure actual on Jetta, Ateca, and Taigo with model-specific payload interpretations/applicability.
- `1118`: boost target on certain engine ECU profiles; not a universal definition for every module.
- `1010`: VW Up engine torque candidate versus Jetta TCU torque-converter loss torque (different ECU roles).

When ECU profile is unknown, output is a set of labelled candidate interpretations, never a single asserted live-data value. The scanner queries one unique DID once per role, then shows every matching profile interpretation as `NOT VERIFIED FOR THIS ECU`. A full automatic profile match remains disabled until a validated fingerprint mapping exists.

## Source repositories and limits

- `bri3d/VW_Flash`: used for VAG-specific UDS identity DID constants and protocol context. It is a VAG ECU flashing repository, not a generic live-data DID catalogue. No flashing, programming, security bypass, or write workflow was copied into this project.
- `python-udsoncan`: used as a UDS client/response-validation reference. The firmware implements a smaller asynchronous embedded subset: one outstanding request, service/echo validation, NRC handling, timeout, and ISO-TP transport.
- `commaai/opendbc`: used only as a CAN/DBC signal reference for MQB signals. DBC CAN signals are not UDS DIDs and are not inserted as `0x22` identifiers.
- OBDb/Pelican-published Audi/VW parameter datasets: used as independent corroboration for specific payload layouts and formulas where an equivalent DID appears on another model. Cross-model matches are kept as separate profile descriptors, not assumed universal.
- `Forbes-Automotive/OpenHaldex-C6` and `Kile-Thomson/OpenHaldex-Edge`: used only to understand Haldex-specific architectures/custom CAN data. Their protocol is not treated as generic OEM UDS DID traffic.
- Pelican vehicle parameter pages are the primary source for the model-specific DID numbers, payload layouts, scales, units, sample examples, and model-year “In testing” / “Not supported” labels. The Jetta catalog additionally includes sample-confirmed `51D4` cylinder-block temperature, `1065` cylinder-head temperature, and `4267` direct-injection count. The Up catalog also includes `147D`, `147F`, `2929`, `209C`, `108F`, `203F`, `20A0`, `2122`, `121C`, `11B8`, `1029`, `1059`, `10CA`, `12B0`, `51D4`, `1065`, `523B`, `120E`, `1212`, `10E9`, `1230`, `2032`, `4267`, `417F`, `4183`, `4185`, pilot/post-injection timing DIDs (`12C8`, `12C7`, `14D1`, `121A`, `121D`, `1631`, `121B`, `1131`, `081A`, `081B`, `205D`, `20C0`), `11EE`, `1221`, `2097`, `1139`, `4268`, `F41F`, `F433`, `F446`, and lambda `15D4`. Other additions include Up `11F0`, `11A3`, `11FF`–`1202`, `39FF`, `1B04`, `2CD8`, `11B9`; Ateca actuator/sensor `3D01`, `3D77`, `39A3`, `3EAC`, `16EC`, `16ED`, `29C7`; Touareg knock retard/voltage records `13F4`, `13F6`, `13FC`, `13FA`, `13F9`, `13FD`, `120E`, `1210`, `120F`, `1211`; and Touareg TCU `2114`, `38F1`. A page entry is not proof that another ECU or vehicle supports the same DID.

## Field-test procedure

1. Allow the existing passive CAN discovery and Mode 01 `41 00` verification to complete.
2. Confirm the log states the verified bitrate and 11-bit/29-bit format. DID scan log includes the locked TX/RX IDs.
3. Turn off periodic PID polling with the runtime command if desired; this does not turn off the verified CAN link or the UDS transaction path.
4. Invoke the existing manual DID scan command. It sends one service-specific read request at a time (VAG `22 DID_H DID_L`; BMW phases may also use `21 localID`), logs the exact TX route, raw response data, negative response NRC, or timeout, then applies only labelled model-specific candidate decoders. The broad scan has no fixed 250 ms minimum gap; it advances after a response or a per-request timeout of up to two seconds.
5. Do not treat positive response as proof of the decoder formula. Capture the ECU's F187/F189/F191/F1A3/F197/F1AD/F19E/F1A2 fingerprint and compare against a validated profile before promoting any candidate.

Host-side strict C compilation and decoder/route/UDS protocol harnesses are used during development. Physical CAN vehicle validation and a full ESP-IDF build for the target ESP32-S3/CrowPanel hardware are still required before field deployment.
# Excluded DIDs

The following identifiers are excluded from both automatic discovery and the
manual DID scan, for every ECU role: `1221`, `16EE`, `104B`, `1131`,
`11D0`, `13FC`, `1164`, `13FD`, `F41F`, `147D`,
`16EC`, `16ED`, `14CC`, `14D1`, `163B`, `167D`, `10E6`, `10E5`, `15B7`,
`11C9`, `1169`, `11FF`, `1200`, `1201`, `1202`, `39FF`, `1B04`, `11B9`,
`1175`, `11B8`, `F446`, `13F6`, `181A`, `11E0`, `F442`, `1356`, `1063`,
and `10D0` through `10DF`.
Their catalog definitions are retained for reference but are not scheduled.
