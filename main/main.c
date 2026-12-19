#include <stdio.h>
#include <string.h>
#include <strings.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_system.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_log.h"
#include "nvs_flash.h"
#include "esp_netif.h"
#include "esp_heap_caps.h"
#include "driver/gpio.h"
#include "esp_task_wdt.h"
#include "soc/soc_caps.h"

// GPS
#include "driver/uart.h"
#define UART_PORT UART_NUM_1
#define BAUD_RATE 9600

// NimBLE
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "host/ble_hs.h"
#include "host/util/util.h"

// LittleFS
#include "esp_littlefs.h"
#include <unistd.h>
#include <sys/time.h>
#include <sys/stat.h>

// Provisioning Web Server
#include "esp_http_server.h"
#include "esp_ota_ops.h"
#include "esp_app_format.h"
#include "esp_rom_crc.h"
#include "lwip/sockets.h"
#include <errno.h>
#include "provision_html.h"

#define STORAGE_BASE_PATH     "/littlefs"
#define TARGETS_LOG_PATH      "/littlefs/targets.txt"
#define DEFS_FILE_PATH        "/littlefs/defs.txt"
#define DEFS_TMP_PATH         "/littlefs/defs.tmp"
#define SETTINGS_FILE_PATH    "/littlefs/settings.txt"
#define SETTINGS_TMP_PATH     "/littlefs/settings.tmp"
#define DEFAULT_GPS_BLINK_SEC 5
#define MAX_GPS_BLINK_SEC     60

#define PROVISION_AP_SSID     "FleetSniffer"
#define PROVISION_AP_PASS     "FleetSniffer"
#define PROVISION_TIMEOUT_MS  60000

// Screen
#include "driver/i2c.h"

//#define PRINT_INTERVAL_MS 5000
#define PRINT_INTERVAL_START_MS 2000
#define PRINT_INTERVAL_END_MS 2000
#define DEVICE_TIMEOUT_MS 10000

#define I2C_MASTER_NUM  0
#define I2C_MASTER_FREQ_HZ 400000
#define OLED_ADDR 0x3C

static bool has_screen = false;
static SemaphoreHandle_t oled_mutex = NULL;
static TaskHandle_t oled_task_handle = NULL;
static TaskHandle_t buzzer_task_handle = NULL;

static char oled_line1[38] = "";
static char oled_line2[38] = "SCANNING";
static char oled_line3[38] = "";

#ifdef CONFIG_IDF_TARGET_ESP32C5
    #define BUZZER_PIN 9 // D9
    #define LED_PIN 27 // built in
    #define TX_PIN 11 // D6
    #define RX_PIN 12 // D7
    #define I2C_MASTER_SDA_IO 23 // D4
    #define I2C_MASTER_SCL_IO 24 // D5
    #define BOOT_BTN_PIN 28
#endif

#ifdef CONFIG_IDF_TARGET_ESP32C6
    #define BUZZER_PIN 20 // D9
    #define LED_PIN 15 //built in
    #define TX_PIN 16 // D6
    #define RX_PIN 17 // D7
    #define RF_SW_PWR_PIN 3    // Power for RF Switch
    #define RF_ANT_SEL_PIN 14  // External Antenna Select
    #define I2C_MASTER_SDA_IO 22 // D4
    #define I2C_MASTER_SCL_IO 23 // D5
    #define BOOT_BTN_PIN 9
#endif

#ifdef CONFIG_IDF_TARGET_ESP32S3
    #define BUZZER_PIN 8 // D9
    #define LED_PIN 21 // built in
    #define TX_PIN 43 // D6
    #define RX_PIN 44 // D7
    #define I2C_MASTER_SDA_IO 5 // D4
    #define I2C_MASTER_SCL_IO 6 // D5
    #define BOOT_BTN_PIN 0
#endif

#define MAX_DEVICES 512

#define MEM_CAPS (MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)

#define MAX_TARGET_SSIDS     64
#define MAX_TARGET_BLE_NAMES 32
#define MAX_TARGET_OUIS      48
#define MAX_IGNORE_NAMES     96

// --- ALERT TARGETS ---
typedef struct {
    uint8_t oui[3];
    const char *description;
} target_oui_t;

typedef struct {
    uint8_t oui[3];
    char description[33];
} runtime_oui_t;

static const char *const default_target_ble_names[] = {
    "AXON"
};

static const char *const default_target_ssids[] = {
    "EMS",
    "Axon"
};

static const target_oui_t default_target_ouis[] = {
    { {0x00, 0x25, 0xDF}, "AXON Enterprise" },
    { {0x00, 0x23, 0xBD}, "Digital Ally" },
    { {0x00, 0x30, 0x44}, "CradlePoint" },
    { {0x00, 0xE0, 0x1C}, "CradlePoint" },
    { {0x00, 0x1D, 0x96}, "WatchGuard Video" }
};

// Mostly SSIDs but could also be bluetooth names.
static const char *const default_ignore_names[] = {
    "H2H",
    "problems",
    "systems",
    "not in use",
    "Public WiFi",
    "Public-WiFi",
    "Bus",
    "CTFCU",
    "dewlanE",
    "ALLSystemsGo",
    "RAI-SIGNAGE",
    "IKE Free Wifi",
    "AMRED",
    "LFwireless",
    "WHUIS",
    "WHMICROS",
    "CO WiFi",
    "CO WiFi 5G",
    "ecoATM",
    "PrePass",
    "SaleemsFamily",
    "SprinterWiFi",
    "IncidentClear",
    "H&R Block",
    "Health Team",
    "Tunnel Hill",
    "PureTech",
    "NiFleet",
    "Penske",
    "Tesla",
    "Drivewyze",
    "CIS-RX",
    "GoEnergy",
    "AVIT",
    "JimmyJohns",
    "Transit",
    "Rivian",
    "MeterTech"
};

static DRAM_ATTR char target_ssids[MAX_TARGET_SSIDS][33];
static DRAM_ATTR char target_ble_names[MAX_TARGET_BLE_NAMES][33];
static DRAM_ATTR runtime_oui_t target_ouis[MAX_TARGET_OUIS];
static DRAM_ATTR char ignore_names[MAX_IGNORE_NAMES][33];

static int num_target_ssids = 0;
static int num_target_ble_names = 0;
static int num_target_ouis = 0;
static int num_ignore_names = 0;

typedef struct {
    const char *raw;
    uint8_t len;
    uint8_t first_lower;
} fast_pattern_t;

static DRAM_ATTR uint8_t tolower_lut[256];
static DRAM_ATTR fast_pattern_t target_ssid_pats[MAX_TARGET_SSIDS];
static DRAM_ATTR fast_pattern_t target_ble_pats[MAX_TARGET_BLE_NAMES];
static DRAM_ATTR fast_pattern_t ignore_pats[MAX_IGNORE_NAMES];

static void init_pattern_array(const char src[][33], fast_pattern_t *dst, int count) {
    for (int i = 0; i < count; i++) {
        size_t len = strlen(src[i]);
        if (len > 255) len = 255;
        dst[i].raw = src[i];
        dst[i].len = (uint8_t)len;
        dst[i].first_lower = (len > 0) ? tolower_lut[(uint8_t)src[i][0]] : 0;
    }
}

static void init_target_tables(void) {
    for (int i = 0; i < 256; i++) {
        tolower_lut[i] = (i >= 'A' && i <= 'Z') ? (uint8_t)(i + 32) : (uint8_t)i;
    }
    init_pattern_array(target_ssids, target_ssid_pats, num_target_ssids);
    init_pattern_array(target_ble_names, target_ble_pats, num_target_ble_names);
    init_pattern_array(ignore_names, ignore_pats, num_ignore_names);
}

static inline bool IRAM_ATTR fast_contains_ci(const char *haystack, int hlen, const fast_pattern_t *pat) {
    int plen = pat->len;
    if (plen == 0 || hlen < plen) return false;

    int limit = hlen - plen;
    uint8_t first = pat->first_lower;
    const char *raw = pat->raw;
    for (int i = 0; i <= limit; i++) {
        if (tolower_lut[(uint8_t)haystack[i]] != first) continue;
        int j = 1;
        while (j < plen && tolower_lut[(uint8_t)haystack[i + j]] == tolower_lut[(uint8_t)raw[j]]) {
            j++;
        }
        if (j == plen) return true;
    }
    return false;
}

static inline bool IRAM_ATTR is_vmac_capable_oui(const uint8_t *oui) {
    return (oui[0] == 0x00 && oui[1] == 0x30 && oui[2] == 0x44) || // CradlePoint
           (oui[0] == 0x00 && oui[1] == 0xE0 && oui[2] == 0x1C) || // CradlePoint
           (oui[0] == 0x28 && oui[1] == 0xA3 && oui[2] == 0x31) || // Sierra Wireless
           (oui[0] == 0x00 && oui[1] == 0x14 && oui[2] == 0x3E);   // AirLink
}

static inline bool IRAM_ATTR is_target_mac(const uint8_t *mac) {
    for (int i = 0; i < num_target_ouis; i++) {
        const uint8_t *oui = target_ouis[i].oui;
        if (mac[0] == oui[0] && mac[1] == oui[1] && mac[2] == oui[2]) {
            return true;
        }
        if ((mac[0] & 0x02) && is_vmac_capable_oui(oui) && mac[1] == oui[1] && mac[2] == oui[2]) {
            return true;
        }
    }
    return false;
}

static const char *get_mac_vendor(const uint8_t *mac, const char *fallback) {
    for (int j = 0; j < num_target_ouis; j++) {
        if (memcmp(mac, target_ouis[j].oui, 3) == 0) {
            return target_ouis[j].description;
        }
    }
    if (mac[0] & 0x02) {
        for (int j = 0; j < num_target_ouis; j++) {
            const uint8_t *oui = target_ouis[j].oui;
            if (is_vmac_capable_oui(oui) && mac[1] == oui[1] && mac[2] == oui[2]) {
                if (oui[1] == 0x30 || oui[1] == 0xE0) return "CradlePoint vMAC";
                if (oui[1] == 0xA3) return "Sierra W vMAC";
                if (oui[1] == 0x14) return "AirLink vMAC";
            }
        }
    }
    return fallback;
}

static char gps_date_str[16] = {0};
static char gps_time_str[16] = {0};
static char gps_lat_str[16] = {0};
static char gps_lon_str[16] = {0};
static int gps_satellites_tracked = 0;
static int temp_sats_in_view = 0;
static bool gps_valid = false;
static volatile bool gps_hardware_detected = false;
static volatile int gps_blink_interval_sec = DEFAULT_GPS_BLINK_SEC;
static volatile bool buzzer_enabled = true;
static volatile bool screen_flip = false;
static volatile bool oled_orientation_dirty = false;

static SemaphoreHandle_t data_mutex = NULL;
static SemaphoreHandle_t gps_mutex = NULL;
static SemaphoreHandle_t fs_mutex = NULL;
static QueueHandle_t log_queue = NULL;

// ---------------------
// OLED Functions
static const uint8_t font5x8[96][5] = {
    {0x00,0x00,0x00,0x00,0x00},{0x00,0x00,0x5F,0x00,0x00},{0x00,0x07,0x00,0x07,0x00},{0x14,0x7F,0x14,0x7F,0x14},
    {0x24,0x2A,0x7F,0x2A,0x12},{0x23,0x13,0x08,0x64,0x62},{0x36,0x49,0x55,0x22,0x50},{0x00,0x05,0x03,0x00,0x00},
    {0x00,0x1C,0x22,0x41,0x00},{0x00,0x41,0x22,0x1C,0x00},{0x08,0x2A,0x1C,0x2A,0x08},{0x08,0x08,0x3E,0x08,0x08},
    {0x00,0x50,0x30,0x00,0x00},{0x08,0x08,0x08,0x08,0x08},{0x00,0x60,0x60,0x00,0x00},{0x20,0x10,0x08,0x04,0x02},
    {0x3E,0x51,0x49,0x45,0x3E},{0x00,0x42,0x7F,0x40,0x00},{0x42,0x61,0x51,0x49,0x46},{0x21,0x41,0x45,0x4B,0x31},
    {0x18,0x14,0x12,0x7F,0x10},{0x27,0x45,0x45,0x45,0x39},{0x3C,0x4A,0x49,0x49,0x30},{0x01,0x71,0x09,0x05,0x03},
    {0x36,0x49,0x49,0x49,0x36},{0x06,0x49,0x49,0x29,0x1E},{0x00,0x36,0x36,0x00,0x00},{0x00,0x56,0x36,0x00,0x00},
    {0x00,0x08,0x14,0x22,0x41},{0x14,0x14,0x14,0x14,0x14},{0x41,0x22,0x14,0x08,0x00},{0x02,0x01,0x51,0x09,0x06},
    {0x32,0x49,0x79,0x41,0x3E},{0x7E,0x11,0x11,0x11,0x7E},{0x7F,0x49,0x49,0x49,0x36},{0x3E,0x41,0x41,0x41,0x22},
    {0x7F,0x41,0x41,0x22,0x1C},{0x7F,0x49,0x49,0x49,0x41},{0x7F,0x09,0x09,0x01,0x01},{0x3E,0x41,0x41,0x51,0x32},
    {0x7F,0x08,0x08,0x08,0x7F},{0x00,0x41,0x7F,0x41,0x00},{0x20,0x40,0x41,0x3F,0x01},{0x7F,0x08,0x14,0x22,0x41},
    {0x7F,0x40,0x40,0x40,0x40},{0x7F,0x02,0x04,0x02,0x7F},{0x7F,0x04,0x08,0x10,0x7F},{0x3E,0x41,0x41,0x41,0x3E},
    {0x7F,0x09,0x09,0x09,0x06},{0x3E,0x41,0x51,0x21,0x5E},{0x7F,0x09,0x19,0x29,0x46},{0x46,0x49,0x49,0x49,0x31},
    {0x01,0x01,0x7F,0x01,0x01},{0x3F,0x40,0x40,0x40,0x3F},{0x1F,0x20,0x40,0x20,0x1F},{0x7F,0x20,0x18,0x20,0x7F},
    {0x63,0x14,0x08,0x14,0x63},{0x03,0x04,0x78,0x04,0x03},{0x61,0x51,0x49,0x45,0x43},{0x00,0x00,0x7F,0x41,0x41},
    {0x02,0x04,0x08,0x10,0x20},{0x41,0x41,0x7F,0x00,0x00},{0x04,0x02,0x01,0x02,0x04},{0x40,0x40,0x40,0x40,0x40},
    {0x00,0x01,0x02,0x04,0x00},{0x20,0x54,0x54,0x54,0x78},{0x7F,0x48,0x44,0x44,0x38},{0x38,0x44,0x44,0x44,0x20},
    {0x38,0x44,0x44,0x48,0x7F},{0x38,0x54,0x54,0x54,0x18},{0x08,0x7E,0x09,0x01,0x02},{0x08,0x14,0x54,0x54,0x3C},
    {0x7F,0x08,0x04,0x04,0x78},{0x00,0x44,0x7D,0x40,0x00},{0x20,0x40,0x44,0x3D,0x00},{0x00,0x7F,0x10,0x28,0x44},
    {0x00,0x41,0x7F,0x40,0x00},{0x7C,0x04,0x18,0x04,0x78},{0x7C,0x08,0x04,0x04,0x78},{0x38,0x44,0x44,0x44,0x38},
    {0x7C,0x14,0x14,0x14,0x08},{0x08,0x14,0x14,0x18,0x7C},{0x7C,0x08,0x04,0x04,0x08},{0x48,0x54,0x54,0x54,0x20},
    {0x04,0x3F,0x44,0x40,0x20},{0x3C,0x40,0x40,0x20,0x7C},{0x1C,0x20,0x40,0x20,0x1C},{0x3C,0x40,0x30,0x40,0x3C},
    {0x44,0x28,0x10,0x28,0x44},{0x0C,0x50,0x50,0x50,0x3C},{0x44,0x64,0x54,0x4C,0x44},{0x00,0x08,0x36,0x41,0x00},
    {0x00,0x00,0x7F,0x00,0x00},{0x00,0x41,0x36,0x08,0x00},{0x08,0x04,0x08,0x10,0x08},{0x00,0x00,0x00,0x00,0x00}
};

static const uint8_t stretch_lut[16] = {
    0x00, 0x03, 0x0C, 0x0F, 0x30, 0x33, 0x3C, 0x3F,
    0xC0, 0xC3, 0xCC, 0xCF, 0xF0, 0xF3, 0xFC, 0xFF
};

static uint8_t oled_prev_x0[8] = {0};
static uint8_t oled_prev_x1[8] = {128, 128, 128, 128, 128, 128, 128, 128};

static void ssd1306_clear(void) {
    if (!has_screen) return;
    uint8_t data[129];
    data[0] = 0x40;
    memset(&data[1], 0x00, 128);
    for (uint8_t page = 0; page < 8; page++) {
        uint8_t cmds[4] = {0x00, (uint8_t)(0xB0 + page), 0x00, 0x10};
        i2c_master_write_to_device(I2C_MASTER_NUM, OLED_ADDR, cmds, 4, pdMS_TO_TICKS(100));
        i2c_master_write_to_device(I2C_MASTER_NUM, OLED_ADDR, data, 129, pdMS_TO_TICKS(100));
        oled_prev_x0[page] = 128;
        oled_prev_x1[page] = 0;
    }
}

static void ssd1306_print_line_2x(uint8_t page, const char* str, bool invert) {
    if (!has_screen || !str || page >= 7) return;

    int len = strlen(str);
    if (len > 21) len = 21;

    int start_x = (128 - (len * 6)) / 2; // Center alignment
    int end_x = start_x + (len * 6);

    int new_px0 = (len > 0) ? start_x : 128;
    int new_px1 = (len > 0) ? end_x : 0;

    int x0 = invert ? 0 : (new_px0 < oled_prev_x0[page] ? new_px0 : oled_prev_x0[page]);
    int x1 = invert ? 128 : (new_px1 > oled_prev_x1[page] ? new_px1 : oled_prev_x1[page]);

    if (x0 < 0) x0 = 0;
    if (x1 > 128) x1 = 128;

    if (x1 <= x0) {
        oled_prev_x0[page] = (uint8_t)new_px0;
        oled_prev_x1[page] = (uint8_t)new_px1;
        return;
    }

    int span = x1 - x0;
    uint8_t data_top[129];
    uint8_t data_bot[129];
    data_top[0] = 0x40;
    data_bot[0] = 0x40;
    memset(&data_top[1], invert ? 0xFF : 0x00, span);
    memset(&data_bot[1], invert ? 0xFF : 0x00, span);

    int idx = 1 + (start_x - x0);
    uint8_t spacer = invert ? 0xFF : 0x00;

    for (int i = 0; i < len; i++) {
        char c = str[i];
        if (c < 32 || c > 127) c = '?';
        const uint8_t *glyph = font5x8[c - 32];
        for (int col = 0; col < 5; col++) {
            uint8_t b = glyph[col];
            if (invert) b = ~b;
            data_top[idx] = stretch_lut[b & 0x0F];
            data_bot[idx] = stretch_lut[b >> 4];
            idx++;
        }
        data_top[idx] = spacer;
        data_bot[idx] = spacer;
        idx++;
    }

    uint8_t col_lo = (uint8_t)(0x00 | (x0 & 0x0F));
    uint8_t col_hi = (uint8_t)(0x10 | (x0 >> 4));

    uint8_t cmds_top[4] = {0x00, (uint8_t)(0xB0 + page), col_lo, col_hi};
    i2c_master_write_to_device(I2C_MASTER_NUM, OLED_ADDR, cmds_top, 4, pdMS_TO_TICKS(100));
    i2c_master_write_to_device(I2C_MASTER_NUM, OLED_ADDR, data_top, 1 + span, pdMS_TO_TICKS(100));

    uint8_t cmds_bot[4] = {0x00, (uint8_t)(0xB0 + page + 1), col_lo, col_hi};
    i2c_master_write_to_device(I2C_MASTER_NUM, OLED_ADDR, cmds_bot, 4, pdMS_TO_TICKS(100));
    i2c_master_write_to_device(I2C_MASTER_NUM, OLED_ADDR, data_bot, 1 + span, pdMS_TO_TICKS(100));

    oled_prev_x0[page] = invert ? 0 : (uint8_t)new_px0;
    oled_prev_x1[page] = invert ? 128 : (uint8_t)new_px1;
}

static void init_oled(void) {
    i2c_config_t conf = {
        .mode = I2C_MODE_MASTER,
        .sda_io_num = I2C_MASTER_SDA_IO,
        .scl_io_num = I2C_MASTER_SCL_IO,
        .sda_pullup_en = GPIO_PULLUP_ENABLE,
        .scl_pullup_en = GPIO_PULLUP_ENABLE,
        .master.clk_speed = I2C_MASTER_FREQ_HZ,
    };
    i2c_param_config(I2C_MASTER_NUM, &conf);
    i2c_driver_install(I2C_MASTER_NUM, conf.mode, 0, 0, 0);

    i2c_cmd_handle_t cmd = i2c_cmd_link_create();
    i2c_master_start(cmd);
    i2c_master_write_byte(cmd, (OLED_ADDR << 1) | I2C_MASTER_WRITE, true);
    i2c_master_stop(cmd);
    esp_err_t ret = i2c_master_cmd_begin(I2C_MASTER_NUM, cmd, pdMS_TO_TICKS(100));
    i2c_cmd_link_delete(cmd);

    if (ret == ESP_OK) {
        has_screen = true;
        uint8_t init_cmds[] = {
            0x00,
            0xAE, 0xD5, 0x80, 0xA8, 0x3F, 0xD3, 0x00, 0x40,
            0x8D, 0x14, 0x20, 0x02,
            (uint8_t)(screen_flip ? 0xA0 : 0xA1),
            (uint8_t)(screen_flip ? 0xC0 : 0xC8),
            0xDA, 0x12,
            0x81, 0xFF, 0xD9, 0xF1, 0xDB, 0x40, 0xA4, 0xA6, 0xAF
        };
        i2c_master_write_to_device(I2C_MASTER_NUM, OLED_ADDR, init_cmds, sizeof(init_cmds), pdMS_TO_TICKS(100));
        snprintf(oled_line1, sizeof(oled_line1), "V: %.18s", esp_app_get_description()->version);
        strlcpy(oled_line2, "SCANNING", sizeof(oled_line2));
        ssd1306_clear();
    }
}

void oled_task(void *pvParameters) {
    char prev_line1[38] = "";
    char prev_line2[38] = "";
    char prev_line3[38] = "";
    char l1[38], l2[38], l3[38];
    bool first_draw = true;

    while (1) {
        if (has_screen) {
            if (oled_orientation_dirty) {
                oled_orientation_dirty = false;
                uint8_t rot_cmds[3] = {
                    0x00,
                    (uint8_t)(screen_flip ? 0xA0 : 0xA1),
                    (uint8_t)(screen_flip ? 0xC0 : 0xC8)
                };
                i2c_master_write_to_device(I2C_MASTER_NUM, OLED_ADDR, rot_cmds, sizeof(rot_cmds), pdMS_TO_TICKS(100));
                ssd1306_clear();
                first_draw = true;
            }
            if (xSemaphoreTake(oled_mutex, portMAX_DELAY)) {
                strlcpy(l1, oled_line1, sizeof(l1));
                strlcpy(l2, oled_line2, sizeof(l2));
                strlcpy(l3, oled_line3, sizeof(l3));
                xSemaphoreGive(oled_mutex);

                if (strcmp(l2, "SCANNING") == 0 && gps_hardware_detected) {
                    strlcpy(l3, "GPS Present", sizeof(l3));
                }

                if (first_draw || strcmp(l1, prev_line1) != 0) {
                    ssd1306_print_line_2x(0, l1, false);
                    strlcpy(prev_line1, l1, sizeof(prev_line1));
                }
                if (first_draw || strcmp(l2, prev_line2) != 0) {
                    ssd1306_print_line_2x(3, l2, false);
                    strlcpy(prev_line2, l2, sizeof(prev_line2));
                }
                if (first_draw || strcmp(l3, prev_line3) != 0) {
                    ssd1306_print_line_2x(6, l3, false);
                    strlcpy(prev_line3, l3, sizeof(prev_line3));
                }
                first_draw = false;
            }
        }
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    }
}

// OLED Functions
// ---------------------

static TaskHandle_t alert_task_handle = NULL;

typedef enum { PROTO_WIFI, PROTO_BLE } protocol_t;

typedef struct {
    uint8_t mac[6];
    protocol_t protocol;
    uint32_t packet_count;
    uint32_t probe_req_count;
    uint32_t probe_resp_count;
    uint32_t beacon_count;
    int8_t strongest_rssi;
    uint8_t channel;
    bool active;
    char name_ssid[33];
    uint32_t last_seen_timestamp;
    bool is_target;
    bool ignored;
    bool logged;
    bool tombstone;
} device_stat_t;

typedef struct {
    device_stat_t dev;
    bool gps_valid;
    char gps_date[16];
    char gps_time[16];
    char gps_lat[16];
    char gps_lon[16];
} log_entry_t;

typedef struct {
    uint16_t idx;
    int8_t rssi;
    bool is_target;
} sort_entry_t;

// Force these arrays into internal Data RAM (DRAM)
static DRAM_ATTR device_stat_t wifi_devices_static[MAX_DEVICES];
static DRAM_ATTR device_stat_t ble_devices_static[MAX_DEVICES];
static sort_entry_t sort_entries[MAX_DEVICES];
static device_stat_t top_print_copy[30];

// Pointers that the rest of the code uses to access that static memory
static device_stat_t *wifi_devices = wifi_devices_static;
static device_stat_t *ble_devices = ble_devices_static;

// O(1) latest-target tracking protected by data_mutex
static volatile bool latest_target_valid = false;
static volatile protocol_t latest_target_proto = PROTO_WIFI;
static volatile int latest_target_idx = 0;
static volatile bool has_unlogged_targets = false;

void print_text_log_to_console() {
    if (fs_mutex) xSemaphoreTake(fs_mutex, portMAX_DELAY);
    FILE* f = fopen(TARGETS_LOG_PATH, "r");
    if (f == NULL) {
        if (fs_mutex) xSemaphoreGive(fs_mutex);
        printf("--- No Target Log Found ---\n");
        return;
    }
    printf("\n--- SAVED TARGETS ---\n");
    printf("MAC Address       | Total | P-Req | P-Rsp | Beacons | RSSI | Chan | SSID | Vendor \n");

    char line[128];
    while (fgets(line, sizeof(line), f) != NULL) {
        printf("%s", line);
        vTaskDelay(1);
    }
    printf("---------------------\n\n");
    fclose(f);
    if (fs_mutex) xSemaphoreGive(fs_mutex);
}

static void write_log_entry_to_stream(FILE *f, const log_entry_t *entry) {
    const device_stat_t *dev = &entry->dev;
    const char *vendor = get_mac_vendor(dev->mac, "Unknown");

    if (entry->gps_valid) {
        fprintf(f, "%02x:%02x:%02x:%02x:%02x:%02x | %-5lu | %-5lu | %-5lu | %-7lu | %-4d | %-4u | %s | %s | [%s %s] | %s, %s\n",
                dev->mac[0], dev->mac[1], dev->mac[2], dev->mac[3], dev->mac[4], dev->mac[5],
                dev->packet_count, dev->probe_req_count, dev->probe_resp_count, dev->beacon_count,
                dev->strongest_rssi, dev->channel, dev->name_ssid[0] ? dev->name_ssid : "<hidden>", vendor,
                entry->gps_date, entry->gps_time, entry->gps_lat, entry->gps_lon);
    } else {
        fprintf(f, "%02x:%02x:%02x:%02x:%02x:%02x | %-5lu | %-5lu | %-5lu | %-7lu | %-4d | %-4u | %s | %s\n",
                dev->mac[0], dev->mac[1], dev->mac[2], dev->mac[3], dev->mac[4], dev->mac[5],
                dev->packet_count, dev->probe_req_count, dev->probe_resp_count, dev->beacon_count,
                dev->strongest_rssi, dev->channel, dev->name_ssid[0] ? dev->name_ssid : "<hidden>", vendor);
    }
}

static void littlefs_log_task(void *pvParameters) {
    log_entry_t entry;
    while (1) {
        if (xQueueReceive(log_queue, &entry, portMAX_DELAY) == pdTRUE) {
            if (xSemaphoreTake(fs_mutex, portMAX_DELAY)) {
                FILE *f = fopen(TARGETS_LOG_PATH, "a");
                if (f != NULL) {
                    write_log_entry_to_stream(f, &entry);
                    while (xQueueReceive(log_queue, &entry, 0) == pdTRUE) {
                        write_log_entry_to_stream(f, &entry);
                    }
                    fflush(f);
                    fsync(fileno(f));
                    fclose(f);
                }
                xSemaphoreGive(fs_mutex);
            }
        }
    }
}

static inline bool IRAM_ATTR mac_eq(const uint8_t *a, const uint8_t *b) {
    return a[0] == b[0] && a[1] == b[1] && a[2] == b[2] &&
           a[3] == b[3] && a[4] == b[4] && a[5] == b[5];
}

static inline void IRAM_ATTR copy_name_safe(char *dst, const char *src, size_t dst_size) {
    size_t i = 0;
    while (i + 1 < dst_size && src[i] != '\0') {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

static uint32_t IRAM_ATTR hash_mac(const uint8_t *mac) {
    uint32_t hash = 5381;
    for (int i = 0; i < 6; i++) {
        hash = ((hash << 5) + hash) + mac[i];
    }
    return hash & (MAX_DEVICES - 1);
}

static bool IRAM_ATTR update_device_record(device_stat_t *list, const uint8_t *mac, protocol_t proto, int8_t rssi, uint8_t channel, uint8_t subtype, const char *name, bool is_target, bool is_ignored) {
    bool should_alert = false;
    if (xSemaphoreTake(data_mutex, 0) == pdTRUE) {
        uint32_t idx = hash_mac(mac);
        int first_free = -1;
        int target_slot = -1;

        for (int i = 0; i < MAX_DEVICES; i++) {
            if (!list[idx].active) {
                if (first_free < 0) first_free = (int)idx;
                if (!list[idx].tombstone) {
                    break;
                }
            } else if (mac_eq(list[idx].mac, mac)) {
                target_slot = (int)idx;
                break;
            }
            idx = (idx + 1) & (MAX_DEVICES - 1);
        }

        if (target_slot >= 0) {
            device_stat_t *rec = &list[target_slot];
            rec->packet_count++;
            if (is_ignored) {
                rec->is_target = false;
                rec->ignored = true;
                if (latest_target_valid && latest_target_proto == proto && latest_target_idx == target_slot) {
                    latest_target_valid = false;
                }
            } else if (is_target && !rec->ignored) {
                if ((name && name[0] != '\0') || rec->name_ssid[0] == '\0') {
                    rec->is_target = true;
                }
            }
            if (proto == PROTO_WIFI) {
                if (subtype == 4) rec->probe_req_count++;
                else if (subtype == 5) rec->probe_resp_count++;
                else if (subtype == 8) rec->beacon_count++;
            }
            if (rssi > rec->strongest_rssi) {
                rec->strongest_rssi = rssi;
                rec->channel = channel;
            }
            if (name && name[0] != '\0') {
                copy_name_safe(rec->name_ssid, name, sizeof(rec->name_ssid));
            }
            rec->last_seen_timestamp = xTaskGetTickCount();
            if (is_target && !rec->ignored && rec->is_target) {
                latest_target_proto = proto;
                latest_target_idx = target_slot;
                latest_target_valid = true;
                if (!rec->logged) has_unlogged_targets = true;
                should_alert = true;
            }
        } else if (first_free >= 0) {
            device_stat_t *rec = &list[first_free];
            for (int k = 0; k < 6; k++) rec->mac[k] = mac[k];
            rec->protocol = proto;
            rec->packet_count = 1;
            rec->probe_req_count = 0;
            rec->probe_resp_count = 0;
            rec->beacon_count = 0;
            rec->strongest_rssi = rssi;
            rec->channel = channel;
            rec->active = true;
            rec->tombstone = false;
            rec->ignored = is_ignored;
            rec->is_target = is_ignored ? false : is_target;
            rec->logged = false;

            if (proto == PROTO_WIFI) {
                if (subtype == 4) rec->probe_req_count = 1;
                else if (subtype == 5) rec->probe_resp_count = 1;
                else if (subtype == 8) rec->beacon_count = 1;
            }

            if (name && name[0] != '\0') {
                copy_name_safe(rec->name_ssid, name, sizeof(rec->name_ssid));
            } else {
                rec->name_ssid[0] = '\0';
            }

            rec->last_seen_timestamp = xTaskGetTickCount();
            if (rec->is_target) {
                latest_target_proto = proto;
                latest_target_idx = first_free;
                latest_target_valid = true;
                has_unlogged_targets = true;
                should_alert = true;
            }
        }
        xSemaphoreGive(data_mutex);
    }
    return should_alert;
}

void buzzer_task(void *pvParameters) {
    gpio_set_direction(BUZZER_PIN, GPIO_MODE_OUTPUT);
    gpio_set_direction(LED_PIN, GPIO_MODE_OUTPUT);
    gpio_set_level(BUZZER_PIN, 0);
    gpio_set_level(LED_PIN, 1);

    while (1) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        if (buzzer_enabled) gpio_set_level(BUZZER_PIN, 1);
        gpio_set_level(LED_PIN, 0);
        vTaskDelay(pdMS_TO_TICKS(150));
        gpio_set_level(BUZZER_PIN, 0);
        gpio_set_level(LED_PIN, 1);
        vTaskDelay(pdMS_TO_TICKS(25));
    }
}

void alert_task(void *pvParameters) {
    #define LOG_BATCH_MAX 8
    device_stat_t log_batch[LOG_BATCH_MAX];

    while (1) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);

        device_stat_t display_target;
        bool have_display = false;
        int log_count = 0;
        bool more_unlogged = false;

        if (xSemaphoreTake(data_mutex, portMAX_DELAY)) {
            if (latest_target_valid) {
                device_stat_t *cand = (latest_target_proto == PROTO_WIFI)
                    ? &wifi_devices[latest_target_idx]
                    : &ble_devices[latest_target_idx];
                if (cand->active && cand->is_target) {
                    display_target = *cand;
                    have_display = true;
                    if (!cand->logged) {
                        cand->logged = true;
                        log_batch[log_count++] = *cand;
                    }
                }
            }

            if (has_unlogged_targets || !have_display) {
                uint32_t newest_ts = 0;
                for (int i = 0; i < MAX_DEVICES; i++) {
                    if (wifi_devices[i].active && wifi_devices[i].is_target) {
                        if (!have_display || wifi_devices[i].last_seen_timestamp >= newest_ts) {
                            newest_ts = wifi_devices[i].last_seen_timestamp;
                            display_target = wifi_devices[i];
                            have_display = true;
                        }
                        if (!wifi_devices[i].logged) {
                            if (log_count < LOG_BATCH_MAX) {
                                wifi_devices[i].logged = true;
                                log_batch[log_count++] = wifi_devices[i];
                            } else {
                                more_unlogged = true;
                            }
                        }
                    }
                }
                for (int i = 0; i < MAX_DEVICES; i++) {
                    if (ble_devices[i].active && ble_devices[i].is_target) {
                        if (!have_display || ble_devices[i].last_seen_timestamp >= newest_ts) {
                            newest_ts = ble_devices[i].last_seen_timestamp;
                            display_target = ble_devices[i];
                            have_display = true;
                        }
                        if (!ble_devices[i].logged) {
                            if (log_count < LOG_BATCH_MAX) {
                                ble_devices[i].logged = true;
                                log_batch[log_count++] = ble_devices[i];
                            } else {
                                more_unlogged = true;
                            }
                        }
                    }
                }
                has_unlogged_targets = more_unlogged;
            }
            xSemaphoreGive(data_mutex);
        }

        // Snapshot GPS once for both top-row display timestamp and async disk log
        bool local_gps_valid = false;
        char local_gps_date[16] = {0};
        char local_gps_time[16] = {0};
        char local_gps_lat[16] = {0};
        char local_gps_lon[16] = {0};
        if ((have_display || log_count > 0) && xSemaphoreTake(gps_mutex, portMAX_DELAY)) {
            local_gps_valid = gps_valid;
            if (local_gps_valid) {
                strlcpy(local_gps_time, gps_time_str, sizeof(local_gps_time));
                if (log_count > 0) {
                    strlcpy(local_gps_date, gps_date_str, sizeof(local_gps_date));
                    strlcpy(local_gps_lat, gps_lat_str, sizeof(local_gps_lat));
                    strlcpy(local_gps_lon, gps_lon_str, sizeof(local_gps_lon));
                }
            }
            xSemaphoreGive(gps_mutex);
        }

        // Prioritize screen display & alert before queuing any disk write
        if (have_display) {
            if (xSemaphoreTake(oled_mutex, portMAX_DELAY)) {
                if (local_gps_valid && strlen(local_gps_time) >= 5 && local_gps_time[2] == ':') {
                    snprintf(oled_line1, sizeof(oled_line1), "%.5s C:%u R:%d",
                             local_gps_time, display_target.channel, display_target.strongest_rssi);
                } else {
                    snprintf(oled_line1, sizeof(oled_line1), "C:%u R:%d",
                             display_target.channel, display_target.strongest_rssi);
                }
                strlcpy(oled_line2, get_mac_vendor(display_target.mac, " "), sizeof(oled_line2));
                snprintf(oled_line3, sizeof(oled_line3), "%s", display_target.name_ssid[0] ? display_target.name_ssid : "<HIDDEN>");
                xSemaphoreGive(oled_mutex);
            }
            if (oled_task_handle) xTaskNotifyGive(oled_task_handle);
            if (buzzer_task_handle) xTaskNotifyGive(buzzer_task_handle);
        }

        // Queue disk writes asynchronously for low-priority littlefs_log_task
        if (log_count > 0 && log_queue != NULL) {
            log_entry_t entry;
            entry.gps_valid = local_gps_valid;
            if (local_gps_valid) {
                strlcpy(entry.gps_date, local_gps_date, sizeof(entry.gps_date));
                strlcpy(entry.gps_time, local_gps_time, sizeof(entry.gps_time));
                strlcpy(entry.gps_lat, local_gps_lat, sizeof(entry.gps_lat));
                strlcpy(entry.gps_lon, local_gps_lon, sizeof(entry.gps_lon));
            }
            for (int i = 0; i < log_count; i++) {
                entry.dev = log_batch[i];
                xQueueSend(log_queue, &entry, 0);
            }
        }

        if (more_unlogged && alert_task_handle) {
            xTaskNotifyGive(alert_task_handle);
        }
    }
}

/* ========================================================================== *
 * WI-FI SNIFFER                                                              *
 * ========================================================================== */
static void IRAM_ATTR wifi_sniffer_cb(void* buf, wifi_promiscuous_pkt_type_t type) {
    if (type != WIFI_PKT_MGMT && type != WIFI_PKT_DATA) return;
    wifi_promiscuous_pkt_t *pkt = (wifi_promiscuous_pkt_t *)buf;
    if (pkt->rx_ctrl.sig_len < 24) return;

    uint8_t *payload = pkt->payload;

    uint16_t fc       = payload[0] | (payload[1] << 8); // Full 16-bit Frame Control (little-endian)
    uint8_t f_type    = (fc >> 2) & 0x3;                // Bits 2-3: 0=Mgmt, 1=Ctrl, 2=Data
    uint8_t f_subtype = (fc >> 4) & 0xF;                // Bits 4-7: 4=Probe Req, 5=Probe Resp, 8=Beacon

    uint8_t *mac_dst = &payload[4];
    uint8_t *mac_src = &payload[10];
    uint8_t *mac_to_log = mac_src;

    char temp_ssid[33];
    temp_ssid[0] = '\0';
    int ssid_len = 0;
    bool trigger = false;
    bool is_ignored = false;
    uint8_t pass_subtype = 0;

    // --- MANAGEMENT FRAME PROCESSING ---
    if (type == WIFI_PKT_MGMT) {
        if (f_type != 0) return; // Must be a Management type frame
        if (f_subtype != 4 && f_subtype != 5 && f_subtype != 8) return;
        pass_subtype = f_subtype;

        if (pkt->rx_ctrl.sig_len > 36) {
            uint8_t *tags = payload + 24;
            if (f_subtype == 8 || f_subtype == 5) tags = payload + 36;
            int max_len = pkt->rx_ctrl.sig_len - (tags - payload);
            int i = 0;
            while (i < max_len - 1) {
                uint8_t tid = tags[i], tlen = tags[i+1];
                if (i + 2 + tlen > max_len) break;
                if (tid == 0 && tlen > 0 && tlen <= 32) {
                    memcpy(temp_ssid, &tags[i+2], tlen);
                    temp_ssid[tlen] = '\0';
                    ssid_len = tlen;
                    break;
                }
                i += 2 + tlen;
            }
        }

        trigger = is_target_mac(mac_src);

        if (!trigger && ssid_len > 0) {
            for (int i = 0; i < num_target_ssids; i++) {
                if (fast_contains_ci(temp_ssid, ssid_len, &target_ssid_pats[i])) {
                    trigger = true;
                    break;
                }
            }
        }
        if (trigger && ssid_len > 0) {
            for (int i = 0; i < num_ignore_names; i++) {
                if (fast_contains_ci(temp_ssid, ssid_len, &ignore_pats[i])) {
                    trigger = false;
                    is_ignored = true;
                    break;
                }
            }
        }
    }
    // --- DATA FRAME PROCESSING ---
    else if (type == WIFI_PKT_DATA) {
        // 1. Check Source MAC
        if (is_target_mac(mac_src)) {
            trigger = true;
        }
        // 2. If not triggered by Source, check Destination MAC
        else if (is_target_mac(mac_dst)) {
            trigger = true;
            mac_to_log = mac_dst; // Log the target destination instead of the sender
        }
    }

    bool should_alert = update_device_record(wifi_devices, mac_to_log, PROTO_WIFI, pkt->rx_ctrl.rssi, pkt->rx_ctrl.channel, pass_subtype, temp_ssid, trigger, is_ignored);

    if (should_alert && alert_task_handle) {
        xTaskNotifyGive(alert_task_handle);
    }
}

#if SOC_WIFI_SUPPORT_5G
static const uint8_t hop_channels[] = {
    // 2.4 GHz (Non-Overlapping)
    1, 6, 11,
    // 5 GHz (U-NII-1 - Natively Non-Overlapping)
    36, 40, 44, 48,
    // 5 GHz (U-NII-2 - Natively Non-Overlapping)
    52, 56, 60, 64,
    // 5 GHz (U-NII-3 - Natively Non-Overlapping)
    149, 153, 157, 161, 165
};
#else
static const uint8_t hop_channels[] = {
    // 2.4 GHz (Non-Overlapping)
    1, 6, 11
};
#endif

const int num_hop_channels = sizeof(hop_channels) / sizeof(hop_channels[0]);


void wifi_channel_hopper(void *pvParameters) {
    int idx = 0;
    while (1) {
        esp_wifi_set_channel(hop_channels[idx], WIFI_SECOND_CHAN_NONE);
        idx++;
        if (idx >= num_hop_channels) {
            idx = 0;
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}

/* ========================================================================== *
 * BLE SCANNER                                                                *
 * ========================================================================== */

static int IRAM_ATTR ble_gap_event_cb(struct ble_gap_event *event, void *arg) {
    if (event->type == BLE_GAP_EVENT_DISC) {
        struct ble_gap_disc_desc *desc = &event->disc;
        char dev_name[33];
        dev_name[0] = '\0';
        int name_len = 0;
        struct ble_hs_adv_fields fields;
        if (ble_hs_adv_parse_fields(&fields, desc->data, desc->length_data) == 0) {
            if (fields.name != NULL && fields.name_len > 0) {
                name_len = fields.name_len < 32 ? fields.name_len : 32;
                memcpy(dev_name, fields.name, name_len);
                dev_name[name_len] = '\0';
            }
        }
        uint8_t mac[6];
        for(int i=0; i<6; i++) mac[i] = desc->addr.val[5-i];

        // Update in ble_gap_event_cb
        bool trigger = is_target_mac(mac);
        bool is_ignored = false;

        if (!trigger && name_len > 0) {
            for (int i = 0; i < num_target_ble_names; i++) {
                if (fast_contains_ci(dev_name, name_len, &target_ble_pats[i])) {
                    trigger = true;
                    break;
                }
            }
        }

        if (trigger && name_len > 0) {
            for (int i = 0; i < num_ignore_names; i++) {
                if (fast_contains_ci(dev_name, name_len, &ignore_pats[i])) {
                    trigger = false;
                    is_ignored = true;
                    break;
                }
            }
        }

        bool should_alert = update_device_record(ble_devices, mac, PROTO_BLE, desc->rssi, 0, 0, dev_name, trigger, is_ignored);

        if (should_alert && alert_task_handle != NULL) {
            xTaskNotifyGive(alert_task_handle);
        }
    }
    return 0;
}

static void ble_on_sync(void) {
    struct ble_gap_disc_params disc_params = {0};
    disc_params.filter_duplicates = 0;
    disc_params.passive = 0;
    disc_params.itvl = 160;
    disc_params.window = 80;

    int rc = ble_gap_disc(BLE_OWN_ADDR_PUBLIC, BLE_HS_FOREVER, &disc_params, ble_gap_event_cb, NULL);
    if (rc != 0) {
        ESP_LOGE("BLE", "ble_gap_disc failed: rc=%d", rc);
    }
}

void ble_host_task(void *param) {
    nimble_port_run();
    nimble_port_freertos_deinit();
}

/* ========================================================================== *
 * CONSOLE OUTPUT                                                             *
 * ========================================================================== */

static int compare_sort_entries(const void *a, const void *b) {
    const sort_entry_t *eA = (const sort_entry_t *)a;
    const sort_entry_t *eB = (const sort_entry_t *)b;
    if (eA->is_target && !eB->is_target) return -1;
    if (!eA->is_target && eB->is_target) return 1;
    return (eB->rssi - eA->rssi);
}

void monitor_print_task(void *pvParameters) {
    const TickType_t timeout_ticks = pdMS_TO_TICKS(DEVICE_TIMEOUT_MS);

    while (1) {
        vTaskDelay(pdMS_TO_TICKS(PRINT_INTERVAL_START_MS));
        int wifi_count = 0, ble_count = 0;
        int wifi_top = 0, ble_top = 0;
        uint32_t current_time = xTaskGetTickCount();

        bool local_gps_valid = false;
        int local_sats = 0;
        char local_date[16] = {0}, local_time[16] = {0}, local_lat[16] = {0}, local_lon[16] = {0};
        if (xSemaphoreTake(gps_mutex, portMAX_DELAY)) {
            local_gps_valid = gps_valid;
            local_sats = gps_satellites_tracked;
            if (local_gps_valid) {
                strlcpy(local_date, gps_date_str, sizeof(local_date));
                strlcpy(local_time, gps_time_str, sizeof(local_time));
                strlcpy(local_lat, gps_lat_str, sizeof(local_lat));
                strlcpy(local_lon, gps_lon_str, sizeof(local_lon));
            }
            xSemaphoreGive(gps_mutex);
        }

        if (xSemaphoreTake(data_mutex, portMAX_DELAY)) {
            for (int i = 0; i < MAX_DEVICES; i++) {
                if (wifi_devices[i].active) {
                    if ((uint32_t)(current_time - wifi_devices[i].last_seen_timestamp) > timeout_ticks) {
                        if (latest_target_valid && latest_target_proto == PROTO_WIFI && latest_target_idx == i) {
                            latest_target_valid = false;
                        }
                        memset(&wifi_devices[i], 0, sizeof(device_stat_t));
                        wifi_devices[i].tombstone = true;
                    } else if (wifi_devices[i].packet_count > 0) {
                        sort_entries[wifi_count].idx = (uint16_t)i;
                        sort_entries[wifi_count].rssi = wifi_devices[i].strongest_rssi;
                        sort_entries[wifi_count].is_target = wifi_devices[i].is_target;
                        wifi_count++;
                    }
                }
            }
            qsort(sort_entries, wifi_count, sizeof(sort_entry_t), compare_sort_entries);
            wifi_top = wifi_count < 30 ? wifi_count : 30;
            for (int i = 0; i < wifi_top; i++) {
                top_print_copy[i] = wifi_devices[sort_entries[i].idx];
            }
            xSemaphoreGive(data_mutex);
        }

        printf("\033[2J\033[H");
        if (local_gps_valid) {
            printf("Date: %s | Time (UTC): %s | Location: %s, %s\n", local_date, local_time, local_lat, local_lon);
        } else if (gps_hardware_detected) {
            printf("GPS Status: SEARCHING | Satellites: %02d \n", local_sats);
        }
        printf("--- WI-FI DEVICES (%d) ---\n", wifi_count);
        printf(" MAC Address       | Total | P-Req | P-Rsp | Beacons | RSSI | Chan | SSID \n");
        for (int i = 0; i < wifi_top; i++) {
            printf(" %02x:%02x:%02x:%02x:%02x:%02x | %-5lu | %-5lu | %-5lu | %-7lu | %-4d | %-4u | %s\n",
                   top_print_copy[i].mac[0], top_print_copy[i].mac[1], top_print_copy[i].mac[2],
                   top_print_copy[i].mac[3], top_print_copy[i].mac[4], top_print_copy[i].mac[5],
                   top_print_copy[i].packet_count, top_print_copy[i].probe_req_count,
                   top_print_copy[i].probe_resp_count, top_print_copy[i].beacon_count,
                   top_print_copy[i].strongest_rssi, top_print_copy[i].channel, top_print_copy[i].name_ssid);
        }

        if (xSemaphoreTake(data_mutex, portMAX_DELAY)) {
            for (int i = 0; i < MAX_DEVICES; i++) {
                if (ble_devices[i].active) {
                    if ((uint32_t)(current_time - ble_devices[i].last_seen_timestamp) > timeout_ticks) {
                        if (latest_target_valid && latest_target_proto == PROTO_BLE && latest_target_idx == i) {
                            latest_target_valid = false;
                        }
                        memset(&ble_devices[i], 0, sizeof(device_stat_t));
                        ble_devices[i].tombstone = true;
                    } else if (ble_devices[i].packet_count > 0) {
                        sort_entries[ble_count].idx = (uint16_t)i;
                        sort_entries[ble_count].rssi = ble_devices[i].strongest_rssi;
                        sort_entries[ble_count].is_target = ble_devices[i].is_target;
                        ble_count++;
                    }
                }
            }
            qsort(sort_entries, ble_count, sizeof(sort_entry_t), compare_sort_entries);
            ble_top = ble_count < 7 ? ble_count : 7;
            for (int i = 0; i < ble_top; i++) {
                top_print_copy[i] = ble_devices[sort_entries[i].idx];
            }
            xSemaphoreGive(data_mutex);
        }

        printf("\n--- BLE DEVICES (%d) ---\n", ble_count);
        printf(" MAC Address       | Packets | RSSI | Name \n");
        for (int i = 0; i < ble_top; i++) {
            printf(" %02x:%02x:%02x:%02x:%02x:%02x | %-7lu | %-4d | %s\n",
                   top_print_copy[i].mac[0], top_print_copy[i].mac[1], top_print_copy[i].mac[2],
                   top_print_copy[i].mac[3], top_print_copy[i].mac[4], top_print_copy[i].mac[5],
                   top_print_copy[i].packet_count, top_print_copy[i].strongest_rssi,
                   top_print_copy[i].name_ssid);
        }

        vTaskDelay(pdMS_TO_TICKS(PRINT_INTERVAL_END_MS));
    }
}

// GPS Task
static void gps_task(void *arg) {
    uart_config_t uart_config = {
        .baud_rate = BAUD_RATE,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    uart_driver_install(UART_PORT, 1024, 0, 0, NULL, 0);
    uart_param_config(UART_PORT, &uart_config);
    uart_set_pin(UART_PORT, TX_PIN, RX_PIN, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    uint8_t data[128];
    char line[128];
    int line_len = 0;
    TickType_t last_blink_tick = 0;
    bool has_blinked = false;
    while (1) {
        int rxBytes = uart_read_bytes(UART_PORT, data, sizeof(data) - 1, pdMS_TO_TICKS(100));
        if (rxBytes > 0 && !gps_hardware_detected) {
            for (int i = 0; i < rxBytes; i++) {
                if (data[i] == '$') {
                    gps_hardware_detected = true;
                    if (oled_task_handle) xTaskNotifyGive(oled_task_handle);
                    break;
                }
            }
        }
        for (int i = 0; i < rxBytes; i++) {
            if (data[i] == '\n') {
                line[line_len] = '\0';
                if (strncmp(line, "$GNRMC", 6) == 0 || strncmp(line, "$GPRMC", 6) == 0) {
                    xSemaphoreTake(gps_mutex, portMAX_DELAY);
                    gps_satellites_tracked = temp_sats_in_view;
                    temp_sats_in_view = 0;
                    xSemaphoreGive(gps_mutex);
                    char *tokens[15];
                    int t_cnt = 0;
                    char *ptr = line;
                    char *token = ptr;
                    while (*ptr) {
                        if (*ptr == ',') {
                            *ptr = '\0';
                            tokens[t_cnt++] = token;
                            token = ptr + 1;
                            if (t_cnt >= 15) break;
                        }
                        ptr++;
                    }
                    if (t_cnt < 15) tokens[t_cnt++] = token;
                    if (t_cnt > 6 && strcmp(tokens[2], "A") == 0) {
                        xSemaphoreTake(gps_mutex, portMAX_DELAY);
                        gps_valid = true;
                        if (t_cnt > 9 && strlen(tokens[9]) >= 6) {
                            snprintf(gps_date_str, sizeof(gps_date_str), "20%c%c-%c%c-%c%c",
                                     tokens[9][4], tokens[9][5],
                                     tokens[9][2], tokens[9][3],
                                     tokens[9][0], tokens[9][1]);
                        }
                        if (strlen(tokens[1]) >= 6) {
                            snprintf(gps_time_str, sizeof(gps_time_str), "%c%c:%c%c:%c%c",
                                     tokens[1][0], tokens[1][1],
                                     tokens[1][2], tokens[1][3],
                                     tokens[1][4], tokens[1][5]);
                        } else {
                            strncpy(gps_time_str, tokens[1], sizeof(gps_time_str)-1);
                        }
                        double lat_deg, lat_min, lon_deg, lon_min;
                        sscanf(tokens[3], "%2lf%lf", &lat_deg, &lat_min);
                        sscanf(tokens[5], "%3lf%lf", &lon_deg, &lon_min);
                        double lat = lat_deg + (lat_min / 60.0);
                        double lon = lon_deg + (lon_min / 60.0);
                        if (tokens[4][0] == 'S') lat = -lat;
                        if (tokens[6][0] == 'W') lon = -lon;
                        snprintf(gps_lat_str, sizeof(gps_lat_str), "%.5f", lat);
                        snprintf(gps_lon_str, sizeof(gps_lon_str), "%.5f", lon);
                        xSemaphoreGive(gps_mutex);
                        int interval_sec = gps_blink_interval_sec;
                        if (interval_sec > 0) {
                            TickType_t now = xTaskGetTickCount();
                            if (!has_blinked || (now - last_blink_tick) >= pdMS_TO_TICKS((uint32_t)interval_sec * 1000)) {
                                gpio_set_level(LED_PIN, 0); // Blink LED on GPS lock
                                vTaskDelay(pdMS_TO_TICKS(50));
                                gpio_set_level(LED_PIN, 1);
                                last_blink_tick = now;
                                has_blinked = true;
                            }
                        }
                    } else {
                        xSemaphoreTake(gps_mutex, portMAX_DELAY);
                        gps_valid = false;
                        xSemaphoreGive(gps_mutex);
                    }
                }
                else if (strlen(line) >= 6 && strncmp(&line[3], "GSV", 3) == 0) {
                    char *tokens[5];
                    int t_cnt = 0;
                    char *ptr = line;
                    char *token = ptr;
                    while (*ptr) {
                        if (*ptr == ',') {
                            *ptr = '\0';
                            tokens[t_cnt++] = token;
                            token = ptr + 1;
                            if (t_cnt >= 4) break;
                        }
                        ptr++;
                    }
                    if (t_cnt < 4) tokens[t_cnt++] = token;

                    // tokens[1] = Total Messages, tokens[2] = Message Number, tokens[3] = Sats in View
                    if (t_cnt >= 4) {
                        int msg_num = atoi(tokens[2]);
                        int sats = atoi(tokens[3]);

                        xSemaphoreTake(gps_mutex, portMAX_DELAY);
                        // If it's the first message of a new burst, reset the accumulator
                        if (msg_num == 1) {
                            temp_sats_in_view = sats;
                        } else {
                            temp_sats_in_view += sats;
                        }
                        gps_satellites_tracked = temp_sats_in_view;
                        xSemaphoreGive(gps_mutex);
                    }
                }
                line_len = 0;
            } else if (data[i] != '\r' && line_len < sizeof(line) - 1) {
                line[line_len++] = (char)data[i];
            }
        }
    }
}

void boot_beep(int beeps) {
    gpio_set_direction(BUZZER_PIN, GPIO_MODE_OUTPUT);
    gpio_set_direction(LED_PIN, GPIO_MODE_OUTPUT);
    gpio_set_level(BUZZER_PIN, 0);
    for (int i = 0; i < beeps; i++) {
        if (buzzer_enabled) gpio_set_level(BUZZER_PIN, 1);
        gpio_set_level(LED_PIN, 0);
        vTaskDelay(pdMS_TO_TICKS(150));
        gpio_set_level(BUZZER_PIN, 0);
        gpio_set_level(LED_PIN, 1);
        vTaskDelay(pdMS_TO_TICKS(150));
    }
}

static TaskHandle_t monitor_print_task_handle = NULL;
static TaskHandle_t wifi_hop_handle = NULL;
static TaskHandle_t gps_task_handle = NULL;

static volatile bool provisioning_active = false;
static volatile bool provisioning_client_connected = false;
static volatile bool provisioning_exit_requested = false;
static volatile bool ota_in_progress = false;
static const char *volatile provisioning_exit_status = "SAVED";
static const char *PROV_TAG = "PROV";
static httpd_handle_t s_httpd = NULL;
static esp_netif_t *s_ap_netif = NULL;
static int s_dns_sock = -1;
static TaskHandle_t s_dns_task_handle = NULL;

static esp_err_t send_captive_redirect(httpd_req_t *req) {
    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", "http://192.168.4.1/");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_send(req, NULL, 0);
    return ESP_OK;
}

static esp_err_t captive_redirect_handler(httpd_req_t *req) {
    return send_captive_redirect(req);
}

static esp_err_t captive_404_handler(httpd_req_t *req, httpd_err_code_t err) {
    (void)err;
    return send_captive_redirect(req);
}

static void dns_captive_portal_task(void *pvParameters) {
    int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_IP);
    if (sock < 0) {
        ESP_LOGE(PROV_TAG, "Failed to create DNS socket: errno %d", errno);
        s_dns_task_handle = NULL;
        vTaskDelete(NULL);
        return;
    }

    struct sockaddr_in server_addr = {
        .sin_family = AF_INET,
        .sin_port = htons(53),
        .sin_addr.s_addr = htonl(INADDR_ANY),
    };
    if (bind(sock, (struct sockaddr *)&server_addr, sizeof(server_addr)) < 0) {
        ESP_LOGE(PROV_TAG, "Failed to bind DNS socket on port 53: errno %d", errno);
        close(sock);
        s_dns_task_handle = NULL;
        vTaskDelete(NULL);
        return;
    }

    s_dns_sock = sock;
    ESP_LOGI(PROV_TAG, "DNS Captive Portal Server active on UDP port 53");

    uint8_t rx[512];
    uint8_t tx[512];
    while (provisioning_active) {
        struct sockaddr_in client_addr;
        socklen_t addr_len = sizeof(client_addr);
        int len = recvfrom(sock, rx, sizeof(rx), 0, (struct sockaddr *)&client_addr, &addr_len);
        if (len < 12) {
            if (len < 0 && errno != EAGAIN && errno != EWOULDBLOCK) break;
            continue;
        }
        // Standard DNS query check
        if ((rx[2] & 0xFA) != 0) continue;

        int q_pos = 12;
        bool valid_qname = true;
        while (q_pos < len && rx[q_pos] != 0) {
            uint8_t lbl_len = rx[q_pos];
            if (lbl_len > 63 || q_pos + 1 + lbl_len >= len) {
                valid_qname = false;
                break;
            }
            q_pos += 1 + lbl_len;
        }
        if (!valid_qname) continue;
        q_pos += 5; // terminating 0 + QTYPE (2) + QCLASS (2)
        if (q_pos > len || q_pos + 16 > (int)sizeof(tx)) continue;

        memcpy(tx, rx, q_pos);
        tx[2] = 0x81; // Response flags
        tx[3] = 0x80;
        tx[6] = 0x00; tx[7] = 0x01; // ANCOUNT = 1
        tx[8] = 0x00; tx[9] = 0x00;
        tx[10] = 0x00; tx[11] = 0x00;

        int ans_pos = q_pos;
        tx[ans_pos++] = 0xC0; // Name pointer
        tx[ans_pos++] = 0x0C; // Points to offset 12
        tx[ans_pos++] = 0x00; tx[ans_pos++] = 0x01; // Type A
        tx[ans_pos++] = 0x00; tx[ans_pos++] = 0x01; // Class IN
        tx[ans_pos++] = 0x00; tx[ans_pos++] = 0x00; // TTL: 60s
        tx[ans_pos++] = 0x00; tx[ans_pos++] = 0x3C;
        tx[ans_pos++] = 0x00; tx[ans_pos++] = 0x04; // Length 4
        tx[ans_pos++] = 192; tx[ans_pos++] = 168; tx[ans_pos++] = 4; tx[ans_pos++] = 1; // 192.168.4.1

        sendto(sock, tx, ans_pos, 0, (struct sockaddr *)&client_addr, addr_len);
    }

    int s = s_dns_sock;
    s_dns_sock = -1;
    if (s >= 0) close(s);
    s_dns_task_handle = NULL;
    vTaskDelete(NULL);
}

static void set_oled_status(const char *l1, const char *l2, const char *l3) {
    if (oled_mutex && xSemaphoreTake(oled_mutex, portMAX_DELAY)) {
        strlcpy(oled_line1, l1 ? l1 : "", sizeof(oled_line1));
        strlcpy(oled_line2, l2 ? l2 : "", sizeof(oled_line2));
        strlcpy(oled_line3, l3 ? l3 : "", sizeof(oled_line3));
        xSemaphoreGive(oled_mutex);
    }
    if (oled_task_handle) xTaskNotifyGive(oled_task_handle);
}

static void load_default_definitions(void) {
    int n_ssid = sizeof(default_target_ssids) / sizeof(default_target_ssids[0]);
    if (n_ssid > MAX_TARGET_SSIDS) n_ssid = MAX_TARGET_SSIDS;
    for (int i = 0; i < n_ssid; i++) {
        strlcpy(target_ssids[i], default_target_ssids[i], sizeof(target_ssids[i]));
    }
    num_target_ssids = n_ssid;

    int n_ble = sizeof(default_target_ble_names) / sizeof(default_target_ble_names[0]);
    if (n_ble > MAX_TARGET_BLE_NAMES) n_ble = MAX_TARGET_BLE_NAMES;
    for (int i = 0; i < n_ble; i++) {
        strlcpy(target_ble_names[i], default_target_ble_names[i], sizeof(target_ble_names[i]));
    }
    num_target_ble_names = n_ble;

    int n_oui = sizeof(default_target_ouis) / sizeof(default_target_ouis[0]);
    if (n_oui > MAX_TARGET_OUIS) n_oui = MAX_TARGET_OUIS;
    for (int i = 0; i < n_oui; i++) {
        memcpy(target_ouis[i].oui, default_target_ouis[i].oui, 3);
        strlcpy(target_ouis[i].description, default_target_ouis[i].description, sizeof(target_ouis[i].description));
    }
    num_target_ouis = n_oui;

    int n_ign = sizeof(default_ignore_names) / sizeof(default_ignore_names[0]);
    if (n_ign > MAX_IGNORE_NAMES) n_ign = MAX_IGNORE_NAMES;
    for (int i = 0; i < n_ign; i++) {
        strlcpy(ignore_names[i], default_ignore_names[i], sizeof(ignore_names[i]));
    }
    num_ignore_names = n_ign;
}

static bool parse_hex_byte(const char *p, uint8_t *out) {
    uint8_t val = 0;
    for (int i = 0; i < 2; i++) {
        char c = p[i];
        val <<= 4;
        if (c >= '0' && c <= '9') val |= (uint8_t)(c - '0');
        else if (c >= 'a' && c <= 'f') val |= (uint8_t)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') val |= (uint8_t)(c - 'A' + 10);
        else return false;
    }
    *out = val;
    return true;
}

static bool parse_oui_line(const char *line, uint8_t oui[3], char *desc, size_t desc_size) {
    while (*line == ' ' || *line == '\t') line++;
    int idx = 0;
    for (int b = 0; b < 3; b++) {
        if (!parse_hex_byte(&line[idx], &oui[b])) return false;
        idx += 2;
        if (b < 2 && (line[idx] == ':' || line[idx] == '-')) idx++;
    }
    const char *p = &line[idx];
    while (*p == ' ' || *p == '\t' || *p == ',' || *p == '|') p++;
    if (*p == '\0') {
        strlcpy(desc, "Target OUI", desc_size);
    } else {
        strlcpy(desc, p, desc_size);
    }
    return true;
}

typedef enum { SEC_NONE, SEC_SSIDS, SEC_BLE, SEC_OUIS, SEC_IGNORE } def_section_t;

static bool parse_definitions_text(char *buf) {
    int new_ssids = 0, new_ble = 0, new_ouis = 0, new_ignore = 0;
    bool saw_section = false;
    def_section_t sec = SEC_NONE;

    char *saveptr = NULL;
    char *line = strtok_r(buf, "\n", &saveptr);
    while (line != NULL) {
        size_t len = strlen(line);
        while (len > 0 && (line[len - 1] == '\r' || line[len - 1] == '\n')) {
            line[--len] = '\0';
        }
        if (len == 0 || line[0] == '#') {
            line = strtok_r(NULL, "\n", &saveptr);
            continue;
        }
        if (strcmp(line, "[ssids]") == 0) { sec = SEC_SSIDS; saw_section = true; }
        else if (strcmp(line, "[ble]") == 0) { sec = SEC_BLE; saw_section = true; }
        else if (strcmp(line, "[ouis]") == 0) { sec = SEC_OUIS; saw_section = true; }
        else if (strcmp(line, "[ignore]") == 0) { sec = SEC_IGNORE; saw_section = true; }
        else {
            switch (sec) {
                case SEC_SSIDS:
                    if (new_ssids < MAX_TARGET_SSIDS) {
                        strlcpy(target_ssids[new_ssids++], line, sizeof(target_ssids[0]));
                    }
                    break;
                case SEC_BLE:
                    if (new_ble < MAX_TARGET_BLE_NAMES) {
                        strlcpy(target_ble_names[new_ble++], line, sizeof(target_ble_names[0]));
                    }
                    break;
                case SEC_OUIS:
                    if (new_ouis < MAX_TARGET_OUIS) {
                        if (parse_oui_line(line, target_ouis[new_ouis].oui, target_ouis[new_ouis].description,
                                           sizeof(target_ouis[0].description))) {
                            new_ouis++;
                        }
                    }
                    break;
                case SEC_IGNORE:
                    if (new_ignore < MAX_IGNORE_NAMES) {
                        strlcpy(ignore_names[new_ignore++], line, sizeof(ignore_names[0]));
                    }
                    break;
                default:
                    break;
            }
        }
        line = strtok_r(NULL, "\n", &saveptr);
    }

    if (!saw_section) return false;
    num_target_ssids = new_ssids;
    num_target_ble_names = new_ble;
    num_target_ouis = new_ouis;
    num_ignore_names = new_ignore;
    return true;
}

static bool save_definitions_to_file(void) {
    bool ok = false;
    if (fs_mutex) xSemaphoreTake(fs_mutex, portMAX_DELAY);
    FILE *f = fopen(DEFS_TMP_PATH, "w");
    if (f != NULL) {
        fprintf(f, "[ssids]\n");
        for (int i = 0; i < num_target_ssids; i++) {
            fprintf(f, "%s\n", target_ssids[i]);
        }
        fprintf(f, "[ble]\n");
        for (int i = 0; i < num_target_ble_names; i++) {
            fprintf(f, "%s\n", target_ble_names[i]);
        }
        fprintf(f, "[ouis]\n");
        for (int i = 0; i < num_target_ouis; i++) {
            fprintf(f, "%02X:%02X:%02X,%s\n",
                    target_ouis[i].oui[0], target_ouis[i].oui[1], target_ouis[i].oui[2],
                    target_ouis[i].description);
        }
        fprintf(f, "[ignore]\n");
        for (int i = 0; i < num_ignore_names; i++) {
            fprintf(f, "%s\n", ignore_names[i]);
        }
        fflush(f);
        fsync(fileno(f));
        fclose(f);
        if (rename(DEFS_TMP_PATH, DEFS_FILE_PATH) == 0) {
            ok = true;
        }
    }
    if (fs_mutex) xSemaphoreGive(fs_mutex);
    return ok;
}

static const char *DEFS_TAG = "DEFS";

static void load_definitions_at_boot(void) {
    bool loaded = false;
    if (fs_mutex) xSemaphoreTake(fs_mutex, portMAX_DELAY);
    FILE *f = fopen(DEFS_FILE_PATH, "r");
    if (f != NULL) {
        fseek(f, 0, SEEK_END);
        long sz = ftell(f);
        fseek(f, 0, SEEK_SET);
        if (sz > 0 && sz <= 16384) {
            char *buf = malloc((size_t)sz + 1);
            if (buf != NULL) {
                size_t n = fread(buf, 1, (size_t)sz, f);
                buf[n] = '\0';
                loaded = parse_definitions_text(buf);
                free(buf);
            }
        }
        fclose(f);
    }
    if (fs_mutex) xSemaphoreGive(fs_mutex);

    if (!loaded) {
        ESP_LOGW(DEFS_TAG, "No valid %s found; seeding built-in defaults", DEFS_FILE_PATH);
        load_default_definitions();
        if (!save_definitions_to_file()) {
            ESP_LOGE(DEFS_TAG, "Failed to write default definitions to %s", DEFS_FILE_PATH);
        }
    } else {
        ESP_LOGI(DEFS_TAG, "Loaded %s", DEFS_FILE_PATH);
    }
    init_target_tables();
    ESP_LOGI(DEFS_TAG, "Active definitions: %d SSIDs, %d BLE, %d OUIs, %d Ignore",
             num_target_ssids, num_target_ble_names, num_target_ouis, num_ignore_names);
}

static bool parse_int_range(const char *p, int min_val, int max_val, int *out_val) {
    while (*p == ' ' || *p == '\t') p++;
    if (*p < '0' || *p > '9') return false;
    char *endptr = NULL;
    long val = strtol(p, &endptr, 10);
    while (*endptr == ' ' || *endptr == '\t' || *endptr == '\r' || *endptr == '\n') endptr++;
    if (*endptr != '\0' || val < min_val || val > max_val) return false;
    *out_val = (int)val;
    return true;
}

static bool parse_settings_text(char *buf, int *gps_blink_io, bool *buzzer_io, bool *flip_io) {
    bool saw_any = false;
    char *saveptr = NULL;
    char *line = strtok_r(buf, "\n", &saveptr);
    while (line != NULL) {
        char *p = line;
        while (*p == ' ' || *p == '\t' || *p == '\r') p++;
        if (*p != '\0' && *p != '#') {
            int val = 0;
            if (strncmp(p, "gps_blink=", 10) == 0) {
                if (!parse_int_range(p + 10, 0, MAX_GPS_BLINK_SEC, &val)) return false;
                *gps_blink_io = val;
                saw_any = true;
            } else if (strncmp(p, "buzzer=", 7) == 0) {
                if (!parse_int_range(p + 7, 0, 1, &val)) return false;
                *buzzer_io = (val != 0);
                saw_any = true;
            } else if (strncmp(p, "flip=", 5) == 0) {
                if (!parse_int_range(p + 5, 0, 1, &val)) return false;
                *flip_io = (val != 0);
                saw_any = true;
            } else if (parse_int_range(p, 0, MAX_GPS_BLINK_SEC, &val)) {
                *gps_blink_io = val;
                saw_any = true;
            } else {
                return false;
            }
        }
        line = strtok_r(NULL, "\n", &saveptr);
    }
    return saw_any;
}

static bool save_settings_to_file(void) {
    bool ok = false;
    if (fs_mutex) xSemaphoreTake(fs_mutex, portMAX_DELAY);
    FILE *f = fopen(SETTINGS_TMP_PATH, "w");
    if (f != NULL) {
        fprintf(f, "gps_blink=%d\nbuzzer=%d\nflip=%d\n",
                gps_blink_interval_sec, buzzer_enabled ? 1 : 0, screen_flip ? 1 : 0);
        fflush(f);
        fsync(fileno(f));
        fclose(f);
        if (rename(SETTINGS_TMP_PATH, SETTINGS_FILE_PATH) == 0) {
            ok = true;
        }
    }
    if (fs_mutex) xSemaphoreGive(fs_mutex);
    return ok;
}

static void load_settings_at_boot(void) {
    int loaded_blink = DEFAULT_GPS_BLINK_SEC;
    bool loaded_buzzer = true;
    bool loaded_flip = false;
    if (fs_mutex) xSemaphoreTake(fs_mutex, portMAX_DELAY);
    FILE *f = fopen(SETTINGS_FILE_PATH, "r");
    if (f != NULL) {
        char buf[128];
        size_t n = fread(buf, 1, sizeof(buf) - 1, f);
        buf[n] = '\0';
        fclose(f);
        parse_settings_text(buf, &loaded_blink, &loaded_buzzer, &loaded_flip);
    }
    if (fs_mutex) xSemaphoreGive(fs_mutex);
    gps_blink_interval_sec = loaded_blink;
    buzzer_enabled = loaded_buzzer;
    screen_flip = loaded_flip;
    ESP_LOGI(DEFS_TAG, "Indicators: GPS blink=%d sec%s, Buzzer=%s, Flip=%s",
             gps_blink_interval_sec, gps_blink_interval_sec == 0 ? " (off)" : "",
             buzzer_enabled ? "On" : "Off", screen_flip ? "180" : "0");
}

static esp_err_t root_get_handler(httpd_req_t *req) {
    httpd_resp_set_type(req, "text/html");
    return httpd_resp_send(req, PROVISION_HTML, HTTPD_RESP_USE_STRLEN);
}

static esp_err_t send_pattern_section(httpd_req_t *req, const char *header, const char list[][33], int count) {
    char line[40];
    esp_err_t res = httpd_resp_sendstr_chunk(req, header);
    if (res != ESP_OK) return res;
    for (int i = 0; i < count; i++) {
        snprintf(line, sizeof(line), "%.32s\n", list[i]);
        res = httpd_resp_sendstr_chunk(req, line);
        if (res != ESP_OK) return res;
    }
    return ESP_OK;
}

static esp_err_t api_defs_get_handler(httpd_req_t *req) {
    httpd_resp_set_type(req, "text/plain");
    char line[64];

    if (send_pattern_section(req, "[ssids]\n", target_ssids, num_target_ssids) != ESP_OK) return ESP_FAIL;
    if (send_pattern_section(req, "[ble]\n", target_ble_names, num_target_ble_names) != ESP_OK) return ESP_FAIL;

    if (httpd_resp_sendstr_chunk(req, "[ouis]\n") != ESP_OK) return ESP_FAIL;
    for (int i = 0; i < num_target_ouis; i++) {
        snprintf(line, sizeof(line), "%02X:%02X:%02X,%.32s\n",
                 target_ouis[i].oui[0], target_ouis[i].oui[1], target_ouis[i].oui[2],
                 target_ouis[i].description);
        if (httpd_resp_sendstr_chunk(req, line) != ESP_OK) return ESP_FAIL;
    }

    if (send_pattern_section(req, "[ignore]\n", ignore_names, num_ignore_names) != ESP_OK) return ESP_FAIL;
    return httpd_resp_sendstr_chunk(req, NULL);
}

static esp_err_t api_defs_post_handler(httpd_req_t *req) {
    if (req->content_len <= 0 || req->content_len > 16384) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid payload size");
        return ESP_FAIL;
    }

    char *buf = malloc((size_t)req->content_len + 1);
    if (!buf) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Out of memory");
        return ESP_FAIL;
    }

    int received = 0;
    while (received < req->content_len) {
        int r = httpd_req_recv(req, buf + received, req->content_len - received);
        if (r <= 0) {
            if (r == HTTPD_SOCK_ERR_TIMEOUT) continue;
            free(buf);
            httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Receive failed");
            return ESP_FAIL;
        }
        received += r;
    }
    buf[received] = '\0';

    bool parsed = parse_definitions_text(buf);
    free(buf);

    if (!parsed) {
        ESP_LOGW(PROV_TAG, "POST /api/defs rejected: malformed payload");
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Malformed definitions payload");
        return ESP_FAIL;
    }

    init_target_tables();
    if (!save_definitions_to_file()) {
        ESP_LOGE(PROV_TAG, "POST /api/defs failed writing %s", DEFS_FILE_PATH);
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Failed to write LittleFS");
        return ESP_FAIL;
    }

    char msg[96];
    snprintf(msg, sizeof(msg), "Saved (%d SSIDs, %d BLE, %d OUIs, %d Ignore)",
             num_target_ssids, num_target_ble_names, num_target_ouis, num_ignore_names);
    ESP_LOGI(PROV_TAG, "%s", msg);
    httpd_resp_set_type(req, "text/plain");
    return httpd_resp_sendstr(req, msg);
}

static esp_err_t api_reset_post_handler(httpd_req_t *req) {
    load_default_definitions();
    init_target_tables();
    if (!save_definitions_to_file()) {
        ESP_LOGE(PROV_TAG, "POST /api/reset failed writing defaults");
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Failed to write defaults");
        return ESP_FAIL;
    }
    ESP_LOGI(PROV_TAG, "Restored built-in default definitions");
    httpd_resp_set_type(req, "text/plain");
    return httpd_resp_sendstr(req, "Restored built-in default definitions.");
}

static esp_err_t send_log_file_response(httpd_req_t *req, bool as_download) {
    httpd_resp_set_type(req, "text/plain");
    if (as_download) {
        httpd_resp_set_hdr(req, "Content-Disposition", "attachment; filename=\"targets.txt\"");
    }

    if (fs_mutex) xSemaphoreTake(fs_mutex, portMAX_DELAY);
    FILE *f = fopen(TARGETS_LOG_PATH, "r");
    if (f == NULL) {
        if (fs_mutex) xSemaphoreGive(fs_mutex);
        return httpd_resp_sendstr(req, as_download ? "" : "(No targets logged yet)\n");
    }

    char chunk[512];
    size_t n;
    esp_err_t res = ESP_OK;
    while ((n = fread(chunk, 1, sizeof(chunk), f)) > 0) {
        res = httpd_resp_send_chunk(req, chunk, (ssize_t)n);
        if (res != ESP_OK) break;
    }
    fclose(f);
    if (fs_mutex) xSemaphoreGive(fs_mutex);

    if (res == ESP_OK) {
        return httpd_resp_send_chunk(req, NULL, 0);
    }
    return res;
}

static esp_err_t api_log_get_handler(httpd_req_t *req) {
    return send_log_file_response(req, false);
}

static esp_err_t download_get_handler(httpd_req_t *req) {
    ESP_LOGI(PROV_TAG, "Downloading %s", TARGETS_LOG_PATH);
    return send_log_file_response(req, true);
}

static esp_err_t download_defs_get_handler(httpd_req_t *req) {
    ESP_LOGI(PROV_TAG, "Downloading %s", DEFS_FILE_PATH);
    httpd_resp_set_hdr(req, "Content-Disposition", "attachment; filename=\"defs.txt\"");
    return api_defs_get_handler(req);
}

static esp_err_t download_template_get_handler(httpd_req_t *req) {
    ESP_LOGI(PROV_TAG, "Downloading defs-template.txt");
    httpd_resp_set_type(req, "text/plain");
    httpd_resp_set_hdr(req, "Content-Disposition", "attachment; filename=\"defs-template.txt\"");
    return httpd_resp_send(req, DEFS_TEMPLATE_TXT, HTTPD_RESP_USE_STRLEN);
}

static esp_err_t favicon_get_handler(httpd_req_t *req) {
    httpd_resp_set_status(req, "204 No Content");
    return httpd_resp_send(req, NULL, 0);
}

static esp_err_t api_clear_log_post_handler(httpd_req_t *req) {
    if (fs_mutex) xSemaphoreTake(fs_mutex, portMAX_DELAY);
    remove(TARGETS_LOG_PATH);
    if (fs_mutex) xSemaphoreGive(fs_mutex);
    ESP_LOGI(PROV_TAG, "Cleared %s", TARGETS_LOG_PATH);
    httpd_resp_set_type(req, "text/plain");
    return httpd_resp_sendstr(req, "Target log cleared.");
}

static esp_err_t api_info_get_handler(httpd_req_t *req) {
    const esp_app_desc_t *desc = esp_app_get_description();
    char info[64];
    snprintf(info, sizeof(info), "%s (%s)", desc->version, CONFIG_IDF_TARGET);
    httpd_resp_set_type(req, "text/plain");
    return httpd_resp_sendstr(req, info);
}

static esp_err_t api_settings_get_handler(httpd_req_t *req) {
    char resp[64];
    snprintf(resp, sizeof(resp), "gps_blink=%d\nbuzzer=%d\nflip=%d\n",
             gps_blink_interval_sec, buzzer_enabled ? 1 : 0, screen_flip ? 1 : 0);
    httpd_resp_set_type(req, "text/plain");
    return httpd_resp_sendstr(req, resp);
}

static esp_err_t api_settings_post_handler(httpd_req_t *req) {
    if (req->content_len <= 0 || req->content_len > 128) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid settings payload");
        return ESP_FAIL;
    }

    char buf[129];
    int received = 0;
    while (received < req->content_len) {
        int r = httpd_req_recv(req, buf + received, req->content_len - received);
        if (r <= 0) {
            if (r == HTTPD_SOCK_ERR_TIMEOUT) continue;
            httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Receive failed");
            return ESP_FAIL;
        }
        received += r;
    }
    buf[received] = '\0';

    int new_blink = gps_blink_interval_sec;
    bool new_buzzer = buzzer_enabled;
    bool new_flip = screen_flip;
    if (!parse_settings_text(buf, &new_blink, &new_buzzer, &new_flip)) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid indicators payload");
        return ESP_FAIL;
    }

    bool flip_changed = (new_flip != screen_flip);
    gps_blink_interval_sec = new_blink;
    buzzer_enabled = new_buzzer;
    screen_flip = new_flip;
    if (!save_settings_to_file()) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Failed to write LittleFS");
        return ESP_FAIL;
    }
    if (flip_changed) {
        oled_orientation_dirty = true;
        if (oled_task_handle) xTaskNotifyGive(oled_task_handle);
    }

    char msg[96];
    if (new_blink == 0) {
        snprintf(msg, sizeof(msg), "Saved indicators (GPS blink: Off, Buzzer: %s, Flip: %s).",
                 new_buzzer ? "On" : "Off", new_flip ? "180" : "0");
    } else {
        snprintf(msg, sizeof(msg), "Saved indicators (GPS blink: %ds, Buzzer: %s, Flip: %s).",
                 new_blink, new_buzzer ? "On" : "Off", new_flip ? "180" : "0");
    }
    ESP_LOGI(PROV_TAG, "%s", msg);
    httpd_resp_set_type(req, "text/plain");
    return httpd_resp_sendstr(req, msg);
}

static esp_err_t api_exit_post_handler(httpd_req_t *req) {
    ESP_LOGI(PROV_TAG, "Exit requested via web UI");
    httpd_resp_set_type(req, "text/plain");
    esp_err_t res = httpd_resp_sendstr(req, "Exiting provisioning mode...");
    provisioning_exit_status = "EXITING";
    provisioning_exit_requested = true;
    return res;
}

static esp_err_t api_ota_post_handler(httpd_req_t *req) {
    const esp_partition_t *update_part = esp_ota_get_next_update_partition(NULL);
    if (update_part == NULL) {
        ESP_LOGE(PROV_TAG, "OTA failed: no next OTA partition found");
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "No OTA partition available");
        return ESP_FAIL;
    }
    if (req->content_len <= 256 || (uint32_t)req->content_len > update_part->size) {
        ESP_LOGW(PROV_TAG, "OTA rejected: size=%d max=%lu", req->content_len, (unsigned long)update_part->size);
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid firmware image size");
        return ESP_FAIL;
    }

    char *buf = malloc(2048);
    if (buf == NULL) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Out of memory");
        return ESP_FAIL;
    }

    esp_ota_handle_t ota_handle = 0;
    bool ota_started = false;
    int remaining = req->content_len;
    int received_total = 0;

    ota_in_progress = true;
    set_oled_status("OTA UPDATE", "RECEIVING...", "");

    while (remaining > 0) {
        int to_read = remaining < 2048 ? remaining : 2048;
        int r = httpd_req_recv(req, buf, (size_t)to_read);
        if (r <= 0) {
            if (r == HTTPD_SOCK_ERR_TIMEOUT) continue;
            ESP_LOGE(PROV_TAG, "OTA recv failed at %d/%d", received_total, req->content_len);
            if (ota_started) esp_ota_abort(ota_handle);
            ota_in_progress = false;
            free(buf);
            httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Receive failed");
            return ESP_FAIL;
        }

        if (!ota_started) {
            if ((uint8_t)buf[0] != ESP_IMAGE_HEADER_MAGIC) {
                ota_in_progress = false;
                free(buf);
                httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid firmware binary (bad magic)");
                return ESP_FAIL;
            }
            esp_err_t err = esp_ota_begin(update_part, OTA_WITH_SEQUENTIAL_WRITES, &ota_handle);
            if (err != ESP_OK) {
                ESP_LOGE(PROV_TAG, "esp_ota_begin failed (%s)", esp_err_to_name(err));
                ota_in_progress = false;
                free(buf);
                httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Failed to start OTA");
                return ESP_FAIL;
            }
            ota_started = true;
            ESP_LOGI(PROV_TAG, "OTA writing %d bytes to %s", req->content_len, update_part->label);
            set_oled_status("OTA UPDATE", "FLASHING...", "");
        }

        esp_err_t err = esp_ota_write(ota_handle, buf, (size_t)r);
        if (err != ESP_OK) {
            ESP_LOGE(PROV_TAG, "esp_ota_write failed (%s)", esp_err_to_name(err));
            esp_ota_abort(ota_handle);
            ota_in_progress = false;
            free(buf);
            httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Flash write failed");
            return ESP_FAIL;
        }
        remaining -= r;
        received_total += r;
    }

    free(buf);

    esp_err_t err = esp_ota_end(ota_handle);
    if (err != ESP_OK) {
        ESP_LOGE(PROV_TAG, "esp_ota_end failed (%s)", esp_err_to_name(err));
        ota_in_progress = false;
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Firmware validation failed");
        return ESP_FAIL;
    }

    err = esp_ota_set_boot_partition(update_part);
    if (err != ESP_OK) {
        ESP_LOGE(PROV_TAG, "esp_ota_set_boot_partition failed (%s)", esp_err_to_name(err));
        ota_in_progress = false;
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Failed to switch boot partition");
        return ESP_FAIL;
    }

    ota_in_progress = false;
    char msg[80];
    snprintf(msg, sizeof(msg), "Firmware updated (%d bytes). Rebooting...", received_total);
    ESP_LOGI(PROV_TAG, "OTA succeeded (%d bytes -> %s) - rebooting", received_total, update_part->label);
    httpd_resp_set_type(req, "text/plain");
    esp_err_t res = httpd_resp_sendstr(req, msg);
    provisioning_exit_status = "OTA UPDATED";
    provisioning_exit_requested = true;
    return res;
}

static void wifi_ap_event_handler(void *arg, esp_event_base_t event_base, int32_t event_id, void *event_data) {
    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_AP_STACONNECTED) {
        wifi_event_ap_staconnected_t *ev = (wifi_event_ap_staconnected_t *)event_data;
        wifi_sta_list_t sta_list;
        int count = 1;
        if (esp_wifi_ap_get_sta_list(&sta_list) == ESP_OK) {
            count = sta_list.num;
        }
        provisioning_client_connected = (count > 0);
        ESP_LOGI(PROV_TAG, "Client connected %02x:%02x:%02x:%02x:%02x:%02x (clients=%d) - timeout paused",
                 ev->mac[0], ev->mac[1], ev->mac[2], ev->mac[3], ev->mac[4], ev->mac[5], count);
    } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_AP_STADISCONNECTED) {
        wifi_event_ap_stadisconnected_t *ev = (wifi_event_ap_stadisconnected_t *)event_data;
        wifi_sta_list_t sta_list;
        int count = 0;
        if (esp_wifi_ap_get_sta_list(&sta_list) == ESP_OK) {
            count = sta_list.num;
        }
        provisioning_client_connected = (count > 0);
        if (count == 0) {
            ESP_LOGW(PROV_TAG, "Client disconnected %02x:%02x:%02x:%02x:%02x:%02x (clients=0) - starting %ds timeout",
                     ev->mac[0], ev->mac[1], ev->mac[2], ev->mac[3], ev->mac[4], ev->mac[5],
                     PROVISION_TIMEOUT_MS / 1000);
        } else {
            ESP_LOGI(PROV_TAG, "Client disconnected %02x:%02x:%02x:%02x:%02x:%02x (clients=%d)",
                     ev->mac[0], ev->mac[1], ev->mac[2], ev->mac[3], ev->mac[4], ev->mac[5], count);
        }
    }
}

static void start_provisioning_mode(void) {
    provisioning_active = true;
    provisioning_client_connected = false;
    provisioning_exit_requested = false;
    ota_in_progress = false;
    provisioning_exit_status = "SAVED";

    if (wifi_hop_handle != NULL) vTaskSuspend(wifi_hop_handle);
    if (monitor_print_task_handle != NULL) vTaskSuspend(monitor_print_task_handle);
    if (gps_task_handle != NULL) vTaskSuspend(gps_task_handle);
    gpio_set_level(LED_PIN, 1);

    set_oled_status("PROVISIONING 60s", "AP: " PROVISION_AP_SSID, "192.168.4.1");

    esp_wifi_set_promiscuous(false);
    esp_wifi_stop();
    ESP_LOGD(PROV_TAG, "Wi-Fi scanning shut down");

    ble_gap_disc_cancel();
    if (nimble_port_stop() == 0) {
        vTaskDelay(pdMS_TO_TICKS(10));
        nimble_port_deinit();
    }
    ESP_LOGD(PROV_TAG, "Bluetooth scanning shut down");

    if (s_ap_netif == NULL) {
        s_ap_netif = esp_netif_create_default_wifi_ap();
    }
    esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_ap_event_handler, NULL, NULL);

    wifi_config_t ap_cfg = {
        .ap = {
            .ssid = PROVISION_AP_SSID,
            .ssid_len = sizeof(PROVISION_AP_SSID) - 1,
            .channel = 6,
            .password = PROVISION_AP_PASS,
            .max_connection = 4,
            .authmode = WIFI_AUTH_WPA2_PSK,
        },
    };
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_AP));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap_cfg));
    ESP_ERROR_CHECK(esp_wifi_start());

    httpd_config_t httpd_cfg = HTTPD_DEFAULT_CONFIG();
    httpd_cfg.max_uri_handlers = 24;
    httpd_cfg.max_open_sockets = 6;
    httpd_cfg.lru_purge_enable = true;
    httpd_cfg.stack_size = 6144;
    httpd_cfg.recv_wait_timeout = 15;
    if (httpd_start(&s_httpd, &httpd_cfg) == ESP_OK) {
        static const httpd_uri_t uri_root     = { .uri = "/",             .method = HTTP_GET,  .handler = root_get_handler };
        static const httpd_uri_t uri_favicon  = { .uri = "/favicon.ico",  .method = HTTP_GET,  .handler = favicon_get_handler };
        static const httpd_uri_t uri_defs_get = { .uri = "/api/defs",     .method = HTTP_GET,  .handler = api_defs_get_handler };
        static const httpd_uri_t uri_defs_pst = { .uri = "/api/defs",     .method = HTTP_POST, .handler = api_defs_post_handler };
        static const httpd_uri_t uri_dl_defs  = { .uri = "/download-defs",    .method = HTTP_GET,  .handler = download_defs_get_handler };
        static const httpd_uri_t uri_dl_tmpl  = { .uri = "/download-template",.method = HTTP_GET,  .handler = download_template_get_handler };
        static const httpd_uri_t uri_reset    = { .uri = "/api/reset",        .method = HTTP_POST, .handler = api_reset_post_handler };
        static const httpd_uri_t uri_log      = { .uri = "/api/log",          .method = HTTP_GET,  .handler = api_log_get_handler };
        static const httpd_uri_t uri_dl       = { .uri = "/download",         .method = HTTP_GET,  .handler = download_get_handler };
        static const httpd_uri_t uri_clear    = { .uri = "/api/clear-log",    .method = HTTP_POST, .handler = api_clear_log_post_handler };
        static const httpd_uri_t uri_info     = { .uri = "/api/info",         .method = HTTP_GET,  .handler = api_info_get_handler };
        static const httpd_uri_t uri_cfg_get  = { .uri = "/api/settings",     .method = HTTP_GET,  .handler = api_settings_get_handler };
        static const httpd_uri_t uri_cfg_pst  = { .uri = "/api/settings",     .method = HTTP_POST, .handler = api_settings_post_handler };
        static const httpd_uri_t uri_exit     = { .uri = "/api/exit",         .method = HTTP_POST, .handler = api_exit_post_handler };
        static const httpd_uri_t uri_ota      = { .uri = "/api/ota",          .method = HTTP_POST, .handler = api_ota_post_handler };
        static const httpd_uri_t uri_gen204   = { .uri = "/generate_204",       .method = HTTP_GET,  .handler = captive_redirect_handler };
        static const httpd_uri_t uri_gen204_b = { .uri = "/gen_204",            .method = HTTP_GET,  .handler = captive_redirect_handler };
        static const httpd_uri_t uri_hotspot  = { .uri = "/hotspot-detect.html", .method = HTTP_GET, .handler = captive_redirect_handler };
        static const httpd_uri_t uri_apple    = { .uri = "/library/test/success.html", .method = HTTP_GET, .handler = captive_redirect_handler };
        static const httpd_uri_t uri_canon    = { .uri = "/canonical.html",     .method = HTTP_GET,  .handler = captive_redirect_handler };
        static const httpd_uri_t uri_connect  = { .uri = "/connecttest.txt",    .method = HTTP_GET,  .handler = captive_redirect_handler };
        static const httpd_uri_t uri_ncsi     = { .uri = "/ncsi.txt",           .method = HTTP_GET,  .handler = captive_redirect_handler };

        httpd_register_uri_handler(s_httpd, &uri_root);
        httpd_register_uri_handler(s_httpd, &uri_favicon);
        httpd_register_uri_handler(s_httpd, &uri_defs_get);
        httpd_register_uri_handler(s_httpd, &uri_defs_pst);
        httpd_register_uri_handler(s_httpd, &uri_dl_defs);
        httpd_register_uri_handler(s_httpd, &uri_dl_tmpl);
        httpd_register_uri_handler(s_httpd, &uri_reset);
        httpd_register_uri_handler(s_httpd, &uri_log);
        httpd_register_uri_handler(s_httpd, &uri_dl);
        httpd_register_uri_handler(s_httpd, &uri_clear);
        httpd_register_uri_handler(s_httpd, &uri_info);
        httpd_register_uri_handler(s_httpd, &uri_cfg_get);
        httpd_register_uri_handler(s_httpd, &uri_cfg_pst);
        httpd_register_uri_handler(s_httpd, &uri_exit);
        httpd_register_uri_handler(s_httpd, &uri_ota);
        httpd_register_uri_handler(s_httpd, &uri_gen204);
        httpd_register_uri_handler(s_httpd, &uri_gen204_b);
        httpd_register_uri_handler(s_httpd, &uri_hotspot);
        httpd_register_uri_handler(s_httpd, &uri_apple);
        httpd_register_uri_handler(s_httpd, &uri_canon);
        httpd_register_uri_handler(s_httpd, &uri_connect);
        httpd_register_uri_handler(s_httpd, &uri_ncsi);
        httpd_register_err_handler(s_httpd, HTTPD_404_NOT_FOUND, captive_404_handler);
    }

    if (s_dns_task_handle == NULL) {
        xTaskCreate(dns_captive_portal_task, "dns_task", 3072, NULL, 5, &s_dns_task_handle);
    }

    printf("\n--- PROVISIONING MODE ---\n");
    printf("Wi-Fi SSID: %s | Password: %s\n", PROVISION_AP_SSID, PROVISION_AP_PASS);
    printf("Web URL:    http://192.168.4.1/\n");
}

static void exit_provisioning_and_restart(const char *status_line) {
    ESP_LOGI(PROV_TAG, "Leaving provisioning mode (%s) - restarting to resume scan", status_line);
    provisioning_active = false;
    int s = s_dns_sock;
    s_dns_sock = -1;
    if (s >= 0) close(s);
    gpio_set_level(LED_PIN, 1);
    set_oled_status(status_line, "RESUMING...", "");
    vTaskDelay(pdMS_TO_TICKS(250));
    if (s_httpd != NULL) {
        httpd_stop(s_httpd);
        s_httpd = NULL;
    }
    esp_wifi_stop();
    esp_restart();
}

static bool poll_boot_button_pressed(void) {
    if (gpio_get_level(BOOT_BTN_PIN) == 0) {
        vTaskDelay(pdMS_TO_TICKS(50));
        if (gpio_get_level(BOOT_BTN_PIN) == 0) {
            while (gpio_get_level(BOOT_BTN_PIN) == 0) {
                vTaskDelay(pdMS_TO_TICKS(25));
            }
            return true;
        }
    }
    return false;
}

static void button_provision_task(void *pvParameters) {
    gpio_config_t btn_cfg = {
        .pin_bit_mask = (1ULL << BOOT_BTN_PIN),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&btn_cfg);

    while (gpio_get_level(BOOT_BTN_PIN) == 0) {
        vTaskDelay(pdMS_TO_TICKS(50));
    }

    while (1) {
        if (poll_boot_button_pressed()) {
            ESP_LOGI(PROV_TAG, "BOOT button (GPIO%d) pressed - entering provisioning mode", BOOT_BTN_PIN);
            start_provisioning_mode();

            TickType_t start_tick = xTaskGetTickCount();
            TickType_t next_blink_tick = start_tick;
            TickType_t led_off_tick = start_tick;
            bool led_is_on = false;
            int last_sec = -1;
            bool was_connected = false;

            while (1) {
                TickType_t now = xTaskGetTickCount();
                if ((int32_t)(now - next_blink_tick) >= 0) {
                    gpio_set_level(LED_PIN, 0); // LED ON (active-low)
                    led_off_tick = now + pdMS_TO_TICKS(50);
                    next_blink_tick = now + pdMS_TO_TICKS(300);
                    led_is_on = true;
                } else if (led_is_on && (int32_t)(now - led_off_tick) >= 0) {
                    gpio_set_level(LED_PIN, 1); // LED OFF
                    led_is_on = false;
                }

                if (provisioning_exit_requested) {
                    exit_provisioning_and_restart(provisioning_exit_status);
                }
                if (!ota_in_progress && poll_boot_button_pressed()) {
                    ESP_LOGI(PROV_TAG, "BOOT button pressed - exiting provisioning mode");
                    exit_provisioning_and_restart("EXITING");
                }
                bool connected = provisioning_client_connected || ota_in_progress;
                if (!connected) {
                    if (was_connected) {
                        was_connected = false;
                        start_tick = now;
                        last_sec = -1;
                    }
                    uint32_t elapsed_ms = (uint32_t)((now - start_tick) * portTICK_PERIOD_MS);
                    if (elapsed_ms >= PROVISION_TIMEOUT_MS) {
                        ESP_LOGW(PROV_TAG, "Provisioning timed out after %ds with no client", PROVISION_TIMEOUT_MS / 1000);
                        exit_provisioning_and_restart("PROV TIMEOUT");
                    }
                    int rem_sec = (int)((PROVISION_TIMEOUT_MS - elapsed_ms + 999) / 1000);
                    if (rem_sec != last_sec) {
                        last_sec = rem_sec;
                        char line1[24];
                        snprintf(line1, sizeof(line1), "PROVISIONING %ds", rem_sec);
                        set_oled_status(line1, "AP: " PROVISION_AP_SSID, "192.168.4.1");
                    }
                } else if (!was_connected) {
                    was_connected = true;
                    set_oled_status("PROVISIONING", "AP: " PROVISION_AP_SSID, "192.168.4.1");
                }
                vTaskDelay(pdMS_TO_TICKS(25));
            }
        }
        vTaskDelay(pdMS_TO_TICKS(50));
    }
}

static bool serial_match_prefix(const char *prefix, uint32_t timeout_ms) {
    TickType_t deadline = xTaskGetTickCount() + pdMS_TO_TICKS(timeout_ms);
    size_t idx = 0;
    size_t len = strlen(prefix);
    while (idx < len) {
        int ch = fgetc(stdin);
        if (ch != EOF) {
            if ((char)ch != prefix[idx]) return false;
            idx++;
        } else {
            if ((int32_t)(xTaskGetTickCount() - deadline) >= 0) return false;
            vTaskDelay(1);
        }
    }
    return true;
}

static bool serial_read_line(char *out, size_t out_size, uint32_t timeout_ms) {
    TickType_t deadline = xTaskGetTickCount() + pdMS_TO_TICKS(timeout_ms);
    size_t idx = 0;
    while (1) {
        int ch = fgetc(stdin);
        if (ch != EOF) {
            if (ch == '\r') continue;
            if (ch == '\n') {
                out[idx] = '\0';
                return true;
            }
            if (idx + 1 < out_size) {
                out[idx++] = (char)ch;
            }
        } else {
            if ((int32_t)(xTaskGetTickCount() - deadline) >= 0) return false;
            vTaskDelay(1);
        }
    }
}

static bool serial_wait_marker(const char *marker, uint32_t timeout_ms) {
    TickType_t deadline = xTaskGetTickCount() + pdMS_TO_TICKS(timeout_ms);
    size_t mlen = strlen(marker);
    size_t matched = 0;
    while (matched < mlen) {
        int ch = fgetc(stdin);
        if (ch != EOF) {
            if ((char)ch == marker[matched]) {
                matched++;
            } else {
                matched = ((char)ch == marker[0]) ? 1 : 0;
            }
        } else {
            if ((int32_t)(xTaskGetTickCount() - deadline) >= 0) return false;
            vTaskDelay(1);
        }
    }
    return true;
}

static bool serial_read_exact(char *buf, size_t len, uint32_t timeout_ms) {
    TickType_t deadline = xTaskGetTickCount() + pdMS_TO_TICKS(timeout_ms);
    size_t got = 0;
    while (got < len) {
        int ch = fgetc(stdin);
        if (ch != EOF) {
            buf[got++] = (char)ch;
            if ((got & 63) == 0) taskYIELD();
        } else {
            if ((int32_t)(xTaskGetTickCount() - deadline) >= 0) return false;
            vTaskDelay(1);
        }
    }
    return true;
}

static void handle_serial_defs_upload(void) {
    if (monitor_print_task_handle != NULL) {
        vTaskSuspend(monitor_print_task_handle);
    }

    char hdr[48];
    if (!serial_read_line(hdr, sizeof(hdr), 1000)) {
        printf("\nERR Header timeout\n");
        fflush(stdout);
        goto resume_out;
    }

    char *endptr = NULL;
    unsigned long len = strtoul(hdr, &endptr, 10);
    unsigned long expected_crc = 0;
    if (endptr == hdr || *endptr != ' ') {
        printf("\nERR Bad header\n");
        fflush(stdout);
        goto resume_out;
    }
    expected_crc = strtoul(endptr + 1, &endptr, 16);
    if (len == 0 || len > 16384) {
        printf("\nERR Invalid size %lu\n", len);
        fflush(stdout);
        goto resume_out;
    }

    char *buf = malloc((size_t)len + 1);
    if (buf == NULL) {
        printf("\nERR Out of memory\n");
        fflush(stdout);
        goto resume_out;
    }

    printf("\nREADY\n");
    fflush(stdout);

    if (!serial_wait_marker(">>>\n", 3000) || !serial_read_exact(buf, (size_t)len, 5000)) {
        free(buf);
        printf("\nERR Data timeout\n");
        fflush(stdout);
        goto resume_out;
    }
    buf[len] = '\0';

    uint32_t actual_crc = esp_rom_crc32_le(0, (const uint8_t *)buf, (uint32_t)len);
    if (actual_crc != (uint32_t)expected_crc) {
        free(buf);
        printf("\nERR CRC mismatch (got %08lx expected %08lx)\n",
               (unsigned long)actual_crc, expected_crc);
        fflush(stdout);
        goto resume_out;
    }

    if (!provisioning_active) {
        esp_wifi_set_promiscuous(false);
        ble_gap_disc_cancel();
        vTaskDelay(pdMS_TO_TICKS(50));
    }

    bool parsed = parse_definitions_text(buf);
    free(buf);
    if (!parsed) {
        printf("\nERR Malformed definitions\n");
        fflush(stdout);
        if (!provisioning_active) {
            esp_wifi_set_promiscuous(true);
            ble_on_sync();
        }
        goto resume_out;
    }

    init_target_tables();
    if (!save_definitions_to_file()) {
        printf("\nERR Failed to write LittleFS\n");
        fflush(stdout);
        if (!provisioning_active) {
            esp_wifi_set_promiscuous(true);
            ble_on_sync();
        }
        goto resume_out;
    }

    printf("\nOK Saved (%d SSIDs, %d BLE, %d OUIs, %d Ignore) - rebooting\n",
           num_target_ssids, num_target_ble_names, num_target_ouis, num_ignore_names);
    fflush(stdout);
    vTaskDelay(pdMS_TO_TICKS(150));
    esp_restart();

resume_out:
    if (monitor_print_task_handle != NULL && !provisioning_active) {
        vTaskResume(monitor_print_task_handle);
    }
}

void terminal_monitor_task(void *pvParameters) {
    setvbuf(stdin, NULL, _IONBF, 0);
    while (1) {
        int c = fgetc(stdin);
        if (c == 'P' || c == 'p') {
            if (monitor_print_task_handle != NULL) {
                vTaskSuspend(monitor_print_task_handle);
            }
            print_text_log_to_console();
            if (monitor_print_task_handle != NULL && !provisioning_active) {
                vTaskResume(monitor_print_task_handle);
            }
        } else if (c == 'D') {
            if (serial_match_prefix("EFS_LOAD ", 200)) {
                handle_serial_defs_upload();
            }
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}

/* ========================================================================== *
 * ENTRY                                                                      *
 * ========================================================================== */

void app_main(void) {
    esp_ota_mark_app_valid_cancel_rollback();
    ESP_ERROR_CHECK(nvs_flash_init());

    esp_vfs_littlefs_conf_t conf = {
        .base_path = STORAGE_BASE_PATH,
        .partition_label = "storage",
        .format_if_mount_failed = true,
        .dont_mount = false,
    };
    esp_err_t fs_err = esp_vfs_littlefs_register(&conf);
    if (fs_err != ESP_OK) {
        ESP_LOGE("LITTLEFS", "Failed to mount LittleFS (%s)", esp_err_to_name(fs_err));
    }

    // Clear logged targets on boot
    //remove(TARGETS_LOG_PATH);

    // print_text_log_to_console();

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    data_mutex = xSemaphoreCreateMutex();
    gps_mutex = xSemaphoreCreateMutex();
    oled_mutex = xSemaphoreCreateMutex();
    fs_mutex = xSemaphoreCreateMutex();
    log_queue = xQueueCreate(16, sizeof(log_entry_t));

    load_definitions_at_boot();
    load_settings_at_boot();
    init_oled();

    xTaskCreate(oled_task, "oled_task", 2560, NULL, 9, &oled_task_handle);
    xTaskCreate(buzzer_task, "buzzer_task", 1536, NULL, 8, &buzzer_task_handle);
    xTaskCreate(alert_task, "alert_task", 2560, NULL, 10, &alert_task_handle);
    xTaskCreate(littlefs_log_task, "littlefs_log", 3584, NULL, 2, NULL);

#ifdef CONFIG_IDF_TARGET_ESP32C6
    // Seeed XIAO ESP32-C6: Route RF to the external U.FL connector
    gpio_reset_pin(RF_SW_PWR_PIN);
    gpio_set_direction(RF_SW_PWR_PIN, GPIO_MODE_OUTPUT);
    gpio_set_level(RF_SW_PWR_PIN, 0); // LOW = Power ON the RF switch

    // Allow RF switch voltage to stabilize
    vTaskDelay(pdMS_TO_TICKS(100));

    gpio_reset_pin(RF_ANT_SEL_PIN);
    gpio_set_direction(RF_ANT_SEL_PIN, GPIO_MODE_OUTPUT);
    gpio_set_level(RF_ANT_SEL_PIN, 1); // HIGH = Select External Antenna
#endif

    esp_log_level_set("wifi", ESP_LOG_WARN);
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_NULL));
    ESP_ERROR_CHECK(esp_wifi_start());

    // wifi_promiscuous_filter_t filter = { .filter_mask = WIFI_PROMIS_FILTER_MASK_MGMT };
    wifi_promiscuous_filter_t filter = { .filter_mask = WIFI_PROMIS_FILTER_MASK_MGMT | WIFI_PROMIS_FILTER_MASK_DATA }; // also data
    ESP_ERROR_CHECK(esp_wifi_set_promiscuous_filter(&filter));
    ESP_ERROR_CHECK(esp_wifi_set_promiscuous_rx_cb(wifi_sniffer_cb));
    ESP_ERROR_CHECK(esp_wifi_set_promiscuous(true));

    // Bluetooth init
    ESP_ERROR_CHECK(nimble_port_init());
    ble_hs_cfg.sync_cb = ble_on_sync;
    nimble_port_freertos_init(ble_host_task);

    xTaskCreate(gps_task, "gps_task", 3072, NULL, 5, &gps_task_handle);
    xTaskCreate(wifi_channel_hopper, "wifi_hop", 1536, NULL, 5, &wifi_hop_handle);
    xTaskCreate(monitor_print_task, "printer", 3072, NULL, 4, &monitor_print_task_handle);
    xTaskCreate(terminal_monitor_task, "term_mon", 4096, NULL, 4, NULL);
    xTaskCreate(button_provision_task, "prov_btn", 4096, NULL, 6, NULL);

/*
    printf("System Tick Rate: %d Hz\n", configTICK_RATE_HZ);
    printf("Tick Period: %lu ms\n", portTICK_PERIOD_MS);
    printf("Max Devices: %d \n", MAX_DEVICES);
*/

/*  # Dont need this, in reality.
    printf("Checking for GPS hardware...\n");
    for (int i = 0; i < 3; i++) {
        if (gps_hardware_detected) break;
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    if (gps_hardware_detected) {
        printf("--> GPS: FOUND\n");
    } else {
        printf("--> GPS: NOT FOUND\n");
    }
    if (has_screen) {
        printf("--> OLED: FOUND\n");
    } else {
        printf("--> OLED: NOT FOUND\n");
    }
*/
    // Beep on boot to know it booted
    boot_beep(3);
}
