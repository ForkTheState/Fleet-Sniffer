Fleet-Sniffer
=============
Design
------------------

Multi-protocol network monitoring tool built on ESP-IDF. This firmware passively scans for 802.11 management frames (Beacons, Probe Requests, Probe Responses), 802.11 data frames (matching source/destination MACs against `target_ouis`), and Bluetooth Low Energy (BLE) advertisements. It cross-references captured MAC addresses, OUIs, SSIDs, and BLE names against embedded watchlists, triggers GPIO buzzer/LED alerts upon detection, and logs matched targets to non-volatile SPIFFS memory.

Supported Hardware
------------------

This project leverages static DRAM allocation and IRAM-pinned interrupt callbacks to handle high-density RF environments without dropping packets. It is explicitly designed to compile across multiple Seeed Studio XIAO ESP32 architectures, assuming the buzzer is connected to **D9**:

*   **ESP32-C5:** Supports dual-band channel hopping (2.4 GHz & 5 GHz).
    *   Hardware pins:
        *   Buzzer: `D9` (`GPIO 9`)
        *   Built-in LED: `GPIO 27`
        *   GPS UART: `TX=D6 (GPIO 11)`, `RX=D7 (GPIO 12)`
*   **ESP32-C6:** High-efficiency 2.4 GHz monitoring (automatically configures `GPIO 3` and `GPIO 14` to route RF to the external U.FL antenna).
    *   Hardware pins:
        *   Buzzer: `D9` (`GPIO 20`)
        *   Built-in LED: `GPIO 15`
        *   GPS UART: `TX=D6 (GPIO 16)`, `RX=D7 (GPIO 17)`
*   **ESP32-S3:** 2.4 GHz monitoring.
    *   Hardware pins:
        *   Buzzer: `D9` (`GPIO 8`)
        *   Built-in LED: `GPIO 21`
        *   GPS UART: `TX=D6 (GPIO 43)`, `RX=D7 (GPIO 44)`

Compile for your specific hardware. The C5 build automatically includes 5 GHz channel sweeping logic (`SOC_WIFI_SUPPORT_5G`).

```bash
idf.py set-target esp32c5 # or esp32c6 / esp32s3
```

Watchlists and Configuration
----------------------------

The system uses hardcoded static arrays in [main/main.c](main/main.c) to identify targets of interest. This is highly effective for auditing specific infrastructure, verifying authorized broadcasts, or tracking fleet vehicles equipped with distinct mobile routers.

These arrays include starter targets and ignore lists. Update them in `main/main.c` to fit your area and operational requirements:

*   **`target_ouis`**: Matches the first 3 bytes of a MAC address to identify specific hardware vendors.
*   **`target_ssids`**: Case-insensitive substring matching for Wi-Fi network names.
*   **`target_ble_names`**: Case-insensitive substring matching for BLE advertisement names.
*   **`ignore_names`**: Blacklist array to filter out false positives across both Wi-Fi SSIDs and BLE names.

SPIFFS Target Logging
---------------------

When a device matches your watchlist, the alert task activates the GPIO buzzer/LED and logs the target to onboard flash memory (`/spiffs/targets.txt`). This ensures data survives reboots or power loss during field operations.

Press `P` (or `p`) in the serial monitor at any time to dump the saved log to the console. The log file is formatted as follows:

```text
--- SAVED TARGETS ---
MAC Address       | Total | P-Req | P-Rsp | Beacons | RSSI | Chan | SSID | Vendor
xx:xx:xx:xx:xx:xx | 3     | 0     | 0     | 3       | -48  | 1    | Network | Unknown | [YYYY-MM-DD 20:10:00] | 38.89555, -77.02519
xx:xx:xx:xx:xx:yy | 3     | 0     | 0     | 3       | -59  | 6    | Network Guest | Unknown | [YYYY-MM-DD 20:10:00] | 38.89555, -77.02519
---------------------
```

GPS Tracking
---------------------------

When a Seeed Studio L76K GPS module is connected via UART (`D6`/`D7` at 9600 baud), the firmware automatically detects it and appends UTC date/time and GPS coordinates to logged detections. If no GPS is attached, the scanner continues without date or location tracking.

Live Terminal Output
--------------------

The console refreshes every 4 seconds, providing a real-time, sorted view of the surrounding RF environment (top 30 Wi-Fi devices and top 7 BLE devices). Devices that match triggering conditions appear at the top. Devices are cleared from the live view after 10 seconds of inactivity to maintain a clean, active operational picture.

Build Instructions
------------------

1. Initialize the ESP-IDF environment (e.g., `v5.5.5`).
2. Set your target chip: `esp32c5`, `esp32c6`, or `esp32s3`.
3. Build the project.
4. Flash and monitor.

```bash
. $IDF_PATH/export.sh
idf.py set-target esp32c5
idf.py build
idf.py flash monitor
```

Mapping
------------------

If using a GPS, you can map the hits later. In the `map/` folder, there is a demo log and Python script to generate an `index.html` file that plots the hits on OpenStreetMap (supporting both current 11-column logs with `Vendor` and legacy 10-column logs):

```bash
python3 -m venv env
. env/bin/activate
pip install -r requirements.txt
python map_generator.py demo_log.txt
```

Hardware Models & PCB Files
---------------------------

The `models/` directory contains custom PCB fabrication files and 3D-printable enclosure designs (`.stl` and `.step` formats) along with reference photos and renders.

For parts lists and step-by-step build instructions for all three hardware builds (Custom PCB, Prototype Board, and Minimal Case), see [ASSEMBLY.md](ASSEMBLY.md).

> **Note:** Files labeled `Complete (DO NOT PRINT)` are assembled reference models only; print the separate `Base` and `Top` parts instead.

### Custom PCB (`models/pcb/` & `models/custom_pcb/`)

Custom PCB build featuring a beeper and switch with a 3D-printed enclosure.

*   **PCB Files (`models/pcb/`):**
    *   Gerbers: [ForkTheState Fleet Sniffer V1.0-Gerber.zip](models/pcb/ForkTheState%20Fleet%20Sniffer%20V1.0-Gerber.zip)
    *   Schematic: [ForkTheState_Fleet_Sniffer_V1.0.pdf](models/pcb/ForkTheState_Fleet_Sniffer_V1.0.pdf)
*   **3D Models (`models/custom_pcb/`):**
    *   STL: [Custom PCB Base.stl](models/custom_pcb/stl/Custom%20PCB%20Base.stl), [Custom PCB Top.stl](models/custom_pcb/stl/Custom%20PCB%20Top.stl), [Custom PCB Complete (DO NOT PRINT).stl](models/custom_pcb/stl/Custom%20PCB%20Complete%20%28DO%20NOT%20PRINT%29.stl)
    *   STEP: [Custom PCB Base.step](models/custom_pcb/step/Custom%20PCB%20Base.step), [Custom PCB Top.step](models/custom_pcb/step/Custom%20PCB%20Top.step), [Custom PCB Complete (DO NOT PRINT).step](models/custom_pcb/step/Custom%20PCB%20Complete%20%28DO%20NOT%20PRINT%29.step)
*   **Images (`models/custom_pcb/images/`):**
    *   [Render.png](models/custom_pcb/images/Render.png), [Parts.jpg](models/custom_pcb/images/Parts.jpg), [Complete PCB.jpg](models/custom_pcb/images/Complete%20PCB.jpg), [3D printed case.jpg](models/custom_pcb/images/3D%20printed%20case.jpg)

### Prototype Board (`models/prototype_board/`)

Full prototype-board-based build using an ElectroCookie Mini PCB Prototype Board, supporting a Seeed XIAO L76K GPS board, OLED or beeper switch, and a 3D-printed case.

*   **3D Models (`models/prototype_board/`):**
    *   STL: [Prototype Board Base.stl](models/prototype_board/stl/Prototype%20Board%20Base.stl), [Prototype Board Top.stl](models/prototype_board/stl/Prototype%20Board%20Top.stl), [Prototype Board Complete (DO NOT PRINT).stl](models/prototype_board/stl/Prototype%20Board%20Complete%20%28DO%20NOT%20PRINT%29.stl)
    *   STEP: [Prototype Board Base.step](models/prototype_board/step/Prototype%20Board%20Base.step), [Prototype Board Top.step](models/prototype_board/step/Prototype%20Board%20Top.step), [Prototype Board Complete (DO NOT PRINT).step](models/prototype_board/step/Prototype%20Board%20Complete%20%28DO%20NOT%20PRINT%29.step)
*   **Images (`models/prototype_board/images/`):**
    *   [Render.png](models/prototype_board/images/Render.png), [Top.jpg](models/prototype_board/images/Top.jpg), [Bottom.jpg](models/prototype_board/images/Bottom.jpg), [Top with OLED.jpg](models/prototype_board/images/Top%20with%20OLED.jpg), [Top with switch.jpg](models/prototype_board/images/Top%20with%20switch.jpg)

### Minimal Case (`models/minimal_case/`)

Compact enclosure designed to protect the device and antenna from snags.

*   **3D Models (`models/minimal_case/`):**
    *   STL: [Minimal Case Base.stl](models/minimal_case/stl/Minimal%20Case%20Base.stl), [Minimal Case Top.stl](models/minimal_case/stl/Minimal%20Case%20Top.stl)
    *   STEP: [Minimal Case Base.step](models/minimal_case/step/Minimal%20Case%20Base.step), [Minimal Case Top.step](models/minimal_case/step/Minimal%20Case%20Top.step)
*   **Images (`models/minimal_case/images/`):**
    *   [Render.png](models/minimal_case/images/Render.png)

TODOs
------------------
- Update parts list
