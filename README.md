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

TODOs
------------------
- Upload board files
- Update parts list
- Upload 3d models.
