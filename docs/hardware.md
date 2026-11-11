# Hardware investigation

## Selected hardware

The owner supplies a US Water Systems Defender whole home RO unit and Home
Assistant. The monitor uses the Seeed Studio XIAO ESP32S3 Sense, its camera
expansion board, and the Seeed Studio Round Display for XIAO.

The [board profile and pin allocation](hardware-board-profile.md) records the
current investigation of the supplied assembly. It separates owner-reported
markings, vendor circuit references, and details still requiring measurement or
runtime confirmation.

Seeed documents camera connections separately from the exposed XIAO pins in its
[XIAO ESP32-S3 getting-started guide](https://wiki.seeedstudio.com/xiao_esp32s3_getting_started/)
and
[pin-multiplexing guide](https://wiki.seeedstudio.com/xiao_esp32s3_pin_multiplexing/).
Use those references and the matching schematics when building a complete pin
allocation; do not infer ESP-IDF GPIO numbers from Arduino `D` labels.

The Round Display is documented as a 240 × 240 touch display on a 39 mm × 39 mm
board. Its v1.1 schematic adds a KE switch that disconnects battery sensing on
D0 and backlight control on D6; it does not swap those signals between pins.
These are vendor specifications, not measurements of the owner's assembly. See
the [Round Display guide](https://wiki.seeedstudio.com/get_start_round_display/)
and the circuit references in the board profile.

## Combined-board caveat

Seeed's [camera guide](https://wiki.seeedstudio.com/xiao_esp32s3_camera_usage/)
includes a Sense-plus-Round-Display example and describes shared microSD bus and
pull-up interactions. It describes both a Sense-slot software approach and a
Round-Display-slot approach involving a J3 modification. This project has
selected neither approach and does not require microSD storage at this stage.
Confirm the actual board revisions and need for storage before any hardware
modification.

Vendor examples establish a starting point for investigation, not acceptance of
our native ESP-IDF drivers or the assembled monitoring device.

Keep raw photographs, serial numbers, installation details, and measurement
sessions in ignored `local/`. Summarize non-private results in this guide as
they become available. Do not invent a panel specification or use vendor
dimensions as a substitute for a physical fit check.

The [mount notes](../hardware/mount/README.md) record measured geometry, models,
and printed fit results. Firmware compilation does not establish board
compatibility, readable images, thermal behavior, or mount fit.
