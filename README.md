ESP32 Passive Network Monitor
=============================
Design
------------------

Multi-protocol network monitoring tool built on the ESP-IDF. This firmware passively scans for 802.11 management frames (Beacons, Probe Requests, Probe Responses), 802.11 data frames, and Bluetooth Low Energy (BLE) advertisements. It cross-references captured MAC addresses, OUIs, SSIDs, and BLE names against watchlists stored in LittleFS, triggers optional Buzzer/OLED alerts upon detection, and logs matched targets to non-volatile LittleFS memory.

Supported Hardware
------------------

This project leverages static DRAM allocation and IRAM-pinned interrupt callbacks to handle high-density RF environments without dropping packets. It is explicitly designed to compile across multiple ESP32 architectures:

*   **ESP32-C5:** Supports dual-band channel hopping (2.4 GHz & 5 GHz).
    *   Hardware pins:
        *   Buzzer (GPIO 9), LED (GPIO 27), BOOT Button (GPIO 28)
        *   GPS UART TX/RX (GPIO 11 / 12), OLED I2C SDA/SCL (GPIO 23 / 24)
*   **ESP32-C6:** High-efficiency 2.4 GHz monitoring (with external U.FL antenna switch).
    *   Hardware pins:
        *   Buzzer (GPIO 20), LED (GPIO 15), BOOT Button (GPIO 9)
        *   RF Switch Power (GPIO 3), Antenna Select (GPIO 14)
        *   GPS UART TX/RX (GPIO 16 / 17), OLED I2C SDA/SCL (GPIO 22 / 23)
*   **ESP32-S3:** 2.4 GHz monitoring.
    *   Hardware pins:
        *   Buzzer (GPIO 8), LED (GPIO 21), BOOT Button (GPIO 0)
        *   GPS UART TX/RX (GPIO 43 / 44), OLED I2C SDA/SCL (GPIO 5 / 6)

Compile for your specific hardware. The C5 build automatically includes 5 GHz channel sweeping logic.

``` bash
idf.py set-target esp32x#
```

Watchlists and Configuration
----------------------------

The system loads case-insensitive definitions from `/littlefs/defs.txt` on boot to identify targets of interest (seeding compact built-in defaults matching `default_definitions.txt` if no valid file exists yet). This is effective for auditing specific infrastructure, verifying authorized broadcasts, or tracking fleet vehicles equipped with distinct mobile routers.

Review alerts, determine false positives, and adjust the four sections (`[ssids]`, `[ble]`, `[ouis]`, `[ignore]`) to fit your operational requirements:

*   **`[ouis]`**: Matches the first 3 bytes of a MAC address (`XX:XX:XX,Description`) to identify specific hardware vendors (plus LAA vMAC matching for supported OUIs when enabled).
*   **`[ssids]`**: Case-insensitive substring matching for Wi-Fi network names.
*   **`[ble]`**: Case-insensitive substring matching for BLE advertisement names.
*   **`[ignore]`**: Case-insensitive substring blacklist to filter out false positives (e.g., busses and Waffle Houses).

### Provisioning Web UI

Press the **BOOT** button while scanning to start provisioning mode without recompiling (the LED blinks for 50 ms every 300 ms so you can tell without a screen):

1.  Connect to Wi-Fi AP `FleetSniffer` (password: `FleetSniffer`).
2.  Open `http://192.168.4.1/`.
3.  Edit sections directly, download a template or `defs.txt`, load a local file into the editor before saving, restore built-in defaults, or view/download/clear `/littlefs/targets.txt`.

If no client connects (or after the last client disconnects), provisioning times out after 60 seconds and reboots back into scanning. Pressing **BOOT** again or saving/exiting from the web UI also reboots into scanning.

### Bulk USB Upload

For provisioning multiple devices over USB without opening the web UI, edit `default_definitions.txt` (or create a gitignored `custom_definitions.txt`) and push it directly via serial:

``` bash
python ./push_defs.py custom_definitions.txt
```

`push_defs.py` automatically detects connected USB serial device(s), validates the file and CRC32, writes `/littlefs/defs.txt` (preserving `/littlefs/targets.txt`), and reboots the board.

LittleFS Target Logging
-----------------------

When a device matches your watchlist, the alert task activates the GPIO buzzer/LED (and updates the SSD1306 OLED if attached) and permanently logs the target to onboard flash memory (`/littlefs/targets.txt`). This ensures data survives reboots or power loss during field operations.

Press `p` in the serial monitor (or open the provisioning web UI) to view the saved log:

``` bash
--- SAVED TARGETS ---
MAC Address       | Total | P-Req | P-Rsp | Beacons | RSSI | Chan | SSID | Vendor
xx:xx:xx:xx:xx:xx | 3     | 0     | 0     | 3       | -48  | 6    | Network | Vendor | [YYYY-MM-DD 20:10:00] | 38.89555, -77.02519
xx:xx:xx:xx:xx:xx | 3     | 0     | 0     | 3       | -59  | 11   | Network Guest | Vendor | [YYYY-MM-DD 20:10:00] | 38.89555, -77.02519
```

GPS Tracking
---------------------

When a Seeed Studios L76K GPS is installed, it will automatically detect GPS and append date and GPS coordinates to logged detections. If there is no GPS, the program will continue without date or location tracking.

Live Terminal Output
--------------------

The console refreshes every 4 seconds, providing a real-time, sorted view of the surrounding RF environment. Devices that match triggering conditions appear at the top. Devices are cleared from the live view after 10 seconds of inactivity to maintain a clean, active operational picture. Press `p` at any time to print `/littlefs/targets.txt`.

Build Instructions
------------------

Tested on ESP-IDF v6.1.1 and v5.5.5.

1.  Initialize the environment.
2.  Set your target chip: esp32c5, c6, or s3.
3.  Build the project.
4.  Flash and monitor.

``` bash
. ./esp-idf-v6.1.1/export.sh
idf.py set-target esp32c5
idf.py build
idf.py flash monitor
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


Mapping Targets
------------------

If using a GPS, you can map the hits later. In the map folder, there is a demo log and python script to generate an index.html file that will map the hits on OpenStreetMap.

``` bash
python3 -m venv env
. env/bin/activate
pip install -r requirements.txt
python map_generator.py demo_log.txt
```
