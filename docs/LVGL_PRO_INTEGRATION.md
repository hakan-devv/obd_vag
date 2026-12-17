# Dashboard editor integration

The firmware uses the SquareLine Studio 1.6.3 project at
`ui_design/squareline_obd_vag/SquareLine_Project.spj`, configured for LVGL 9.6
and 320x240. The older `ui_design/obd_vag_ui` LVGL Pro project is retained as a
separate design and is not compiled into the firmware.

Open the SquareLine project to edit the header, five cards, bars and page-dot
container. Example values and the three dots are for preview only. Preserve the
screen and widget names `Screen1`, `Voltage`, `OilTemperature`,
`CoolantTemperature`, `CanStatus`, `CanStatusDot`, `PageDots`, `Row1` through
`Row5`, `Title1` through `Title5`, `Icon1` through `Icon5`, `Bar1` through
`Bar5`, `Value1` through `Value5`, and `Secondary1` through `Secondary5`;
the firmware uses these exported names to update the display. `CanStatusDot` is
an editable container with an opaque background; its background colour and
the status label's text colour are set by the firmware at runtime. The firmware
also controls row visibility, text, icons, bar values/colours and the actual
page dots. Header icons are editable labels using the subset icon font
`Font1`; the five card icons use the same font. Font Awesome Free 6.7.2 and
its SIL OFL license are in the project's `assets/fonts` folder. Standard PID
icons are mapped by PID; DID icons use broad name categories, with a generic
icon for unclassified names. An icon does not establish a measurement's
meaning or source. When changing the icon font, retain all glyphs used by
`dashboard_icons.c`. A value may automatically use Montserrat 16 or 12 when
it does not fit in its card; long text scrolls.

After editing, save the project and use **Export > Export UI Files** to export
into `ui_design/squareline_obd_vag/export_files`. The firmware compiles the
sources listed in `filelist.txt`; rerun `idf.py reconfigure` if files are added
or removed. Do not edit the exported C and H files by hand, since a subsequent
export overwrites them. Do not export the board template or its LVGL library
over the ESP-IDF project. The project enables Montserrat 12, 16 and 20; enable
any additional built-in fonts selected in SquareLine in ESP-IDF as well.

The C bridge selects bitmap-supported PIDs and supported/not-ready decoded
DIDs, removes excluded DIDs, fills each page with up to five metrics, and
changes pages on a horizontal swipe. The bottom dots indicate the number of
pages, not the number of metrics. Stale or invalid readings show `--`.
The header displays fresh PID 0x42 control-module voltage, or fresh decoded DID
0xF442 control-module/terminal 30 voltage if the PID is unavailable or stale.
These are ECU readings, not independent battery measurements. Coolant uses PID
0x05. Engine oil temperature uses supported PID 0x5C; only if it is unsupported
can a selected engine-oil-temperature DID in Celsius be used. Unsupported or stale header values show `--`.
The stale window is `max(8000 ms, min(5 * interval + 3000 ms, interval + 15000 ms))`;
polling intervals themselves do not change.
CAN and OBD status
text reflects the events reported by the diagnostic client, not a continuous
physical-link monitor. `CAN OFFLINE` means that the discovery scan found no
valid CAN traffic; it does not conclusively establish a physical disconnection.

Bar colours are **illustrative only**, not safe operating limits or a vehicle
warning system. They do not replace the vehicle's own warnings or manual.
PID and decoded DID card titles use their diagnostic catalog names. Long
titles scroll; DID names up to 79 bytes and units up to 11 bytes fit in the
display buffers. Longer values are rejected with an error log, not truncated.
An undecoded response is labeled with its DID and shown as raw bytes instead.
For parameters with visual thresholds, values below the warning threshold
use a white bar. For PIDs 0x05 and 0x5C, orange/red/blinking begin respectively at
105/115/120 C and 120/135/145 C. For PID 0x0B (absolute manifold pressure)
they begin at 180/230/250 kPa; for PID 0x70 they begin at 200/260/300 kPa
using the reported pressure without converting it to gauge pressure. Pressure
references and normal values depend on the vehicle. A commanded-only PID 0x70
is labelled `Commanded boost pressure` and uses a neutral bar instead of these thresholds.
For intake-air PID 0x0F they begin at 60/80/90 C, and for EGT PIDs 0x78/0x79
at 700/850/950 C. Engine-oil DIDs do not appear as metric cards.
The oil header prefers supported PID 0x5C and shows `--` if it is stale. When
that PID is unsupported, the header displays the selected fresh, plausible DID.
The selected DID remains fixed for the connection and the other oil candidates
are not displayed or continuously polled. The candidate is not necessarily
verified for this vehicle.
RPM PID 0x0C uses a 0–8000 rpm display scale, with orange/red/blinking at
3250/4100/5000 rpm. These fixed illustrative thresholds do not account for
different engine redlines.
Other standard PIDs use a neutral bar scaled to the protocol's encoding range,
which is not an operating range. Other DIDs have no known generic range and
therefore display an unfilled neutral track. Blinking alternates between red and
orange approximately every 150 ms. These values are not manufacturer-calibrated.

Registering a custom initializer with `vehicle_ui_register_generated_init`
replaces the dashboard and does not automatically connect the bridge.
Device testing is still required for the display, touch gestures and CAN.
