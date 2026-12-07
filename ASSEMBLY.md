Materials and Assembly
======================

This guide covers materials and assembly for the three hardware enclosure/PCB options in `models/`.

> **Note:** For 3D-printed parts, print the separate `Base` and `Top` files. Files labeled `Complete (DO NOT PRINT)` are assembled reference models only.

---

1. Custom PCB Build
-------------------

A compact build using the custom `ForkTheState Fleet Sniffer V1.0` PCB with an onboard buzzer and DIP switch to mute/enable audio alerts.

### Materials

1. **Seeed Studio XIAO ESP32** (`ESP32-C5`, `ESP32-C6`, or `ESP32-S3`): https://www.seeedstudio.com/Seeed-Studio-XIAO-c-2428.html
2. **Custom PCB (`ForkTheState Fleet Sniffer V1.0`)**: Fabricate from [ForkTheState Fleet Sniffer V1.0-Gerber.zip](models/pcb/ForkTheState%20Fleet%20Sniffer%20V1.0-Gerber.zip) (see [ForkTheState_Fleet_Sniffer_V1.0.pdf](models/pcb/ForkTheState_Fleet_Sniffer_V1.0.pdf) for the schematic)
3. **3V Active Buzzer**: https://www.amazon.com/dp/B07VRK7ZPF
4. **1-Position DIP Switch** (2.54 mm pitch, e.g., `PZ2.54-1X4PZZ-L11.5` footprint): https://www.amazon.com/dp/B07M9YJKQ6
5. **External U.FL Antenna** (optional / included with some Seeed XIAOs)
6. **3D-Printed Case**: [Custom PCB Base.stl](models/custom_pcb/stl/Custom%20PCB%20Base.stl) & [Custom PCB Top.stl](models/custom_pcb/stl/Custom%20PCB%20Top.stl)

### Assembly

1. Solder the Seeed Studio XIAO ESP32 onto the `U1` footprint of the custom PCB.
2. Solder the 3V active buzzer into the `BUZZER` pads, matching the `+` and `-` markings on the silkscreen.
3. Solder the 1-position DIP switch into the `DIP-SWITCH` footprint.
4. Connect the U.FL external antenna to the XIAO board if using one.
5. Seat the assembled PCB into [Custom PCB Base.stl](models/custom_pcb/stl/Custom%20PCB%20Base.stl) and tuck the antenna neatly inside the enclosure (see [Complete PCB.jpg](models/custom_pcb/images/Complete%20PCB.jpg)).
6. Place [Custom PCB Top.stl](models/custom_pcb/stl/Custom%20PCB%20Top.stl) over the base, aligning the cutouts with the buzzer, DIP switch, and USB-C port (see [3D printed case.jpg](models/custom_pcb/images/3D%20printed%20case.jpg)).

---

2. Prototype Board Build
------------------------

A full prototype-board-based build using an ElectroCookie Mini PCB Prototype Board, Seeed Studio XIAO L76K GPS module, and a 3V active buzzer (with optional OLED/switch configurations).

### Materials

1. **Seeed Studio XIAO** (`ESP32-C5`, `ESP32-C6`, or `ESP32-S3`): https://www.seeedstudio.com/Seeed-Studio-XIAO-c-2428.html
2. **Seeed Studio XIAO L76K GPS**: https://www.seeedstudio.com/L76K-GNSS-Module-for-Seeed-Studio-XIAO-p-5864.html
3. **ElectroCookie Mini PCB Prototype Board**: https://www.amazon.com/dp/B081MSKJJX
4. **3V Active Buzzer**: https://www.amazon.com/dp/B07VRK7ZPF
5. **2mm Screws**: https://www.amazon.com/dp/B0CQP76MD8
6. **3D-Printed Case**: [Prototype Board Base.stl](models/prototype_board/stl/Prototype%20Board%20Base.stl) & [Prototype Board Top.stl](models/prototype_board/stl/Prototype%20Board%20Top.stl)

### Assembly

1. Solder female headers onto the L76K GPS board.
2. Make sure the XIAO board is fully seated into the proto board.
3. Solder at least the `GND` and `D9` pins on the XIAO to the protoboard at `F2` and `F5`.
4. Solder the positive leg of the beeper to `I5` and the negative leg to `I2`.
5. Seat the L76K board female pins onto the XIAO board male pins.
6. Wrap the GPS antenna wire around the antenna and neatly tuck it under the proto board.
7. Screw 4x 2mm screws through the proto board corners to lock it into the base.
8. Attach [Prototype Board Top.stl](models/prototype_board/stl/Prototype%20Board%20Top.stl) (see [models/prototype_board/images/](models/prototype_board/images/) for reference photos of standard, OLED, and switch layouts).

---

3. Minimal Case Build
---------------------

A minimal enclosure designed solely to protect the XIAO board and external antenna from snags.

### Materials

1. **Seeed Studio XIAO ESP32** (`ESP32-C5`, `ESP32-C6`, or `ESP32-S3`): https://www.seeedstudio.com/Seeed-Studio-XIAO-c-2428.html
2. **External U.FL Antenna** (optional / included with XIAO ESP32-C5/C6)
3. **3D-Printed Case**: [Minimal Case Base.stl](models/minimal_case/stl/Minimal%20Case%20Base.stl) & [Minimal Case Top.stl](models/minimal_case/stl/Minimal%20Case%20Top.stl)

### Assembly

1. Connect the U.FL antenna to the XIAO ESP32 if using one, and route the antenna first. Bend/tent it ever so slightly upward so it slides cleanly into the enclosure. Once in place you can flatten it. There is enough room for it to be flat against the bottom.
2. Place the XIAO ESP32 into [Minimal Case Base.stl](models/minimal_case/stl/Minimal%20Case%20Base.stl) with the USB-C port aligned to the cutout (see [Render.png](models/minimal_case/images/Render.png)).
3. Fit [Minimal Case Top.stl](models/minimal_case/stl/Minimal%20Case%20Top.stl) onto the base to enclose the board and antenna.
