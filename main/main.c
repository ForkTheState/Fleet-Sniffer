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

// SPIFFS
#include "esp_spiffs.h"
#include <sys/time.h>
#include <sys/stat.h>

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

static char oled_line1[38] = "WAITING FOR";
static char oled_line2[38] = "TARGET";
static char oled_line3[38] = "";

#ifdef CONFIG_IDF_TARGET_ESP32C5
    #define BUZZER_PIN 9 // D9
    #define LED_PIN 27 // built in
    #define TX_PIN 11 // D6
    #define RX_PIN 12 // D7
    #define I2C_MASTER_SDA_IO 23 // D4
    #define I2C_MASTER_SCL_IO 24 // D5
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
#endif

#ifdef CONFIG_IDF_TARGET_ESP32S3
    #define BUZZER_PIN 8 // D9
    #define LED_PIN 21 // built in
    #define TX_PIN 43 // D6
    #define RX_PIN 44 // D7
    #define I2C_MASTER_SDA_IO 5 // D4
    #define I2C_MASTER_SCL_IO 6 // D5
#endif

#define MAX_DEVICES 512

#define MEM_CAPS (MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)

// --- ALERT TARGETS ---
typedef struct {
    uint8_t oui[3];
    const char *description;
} target_oui_t;

static DRAM_ATTR const char *target_ble_names[] = {
    "AXON"
};

static DRAM_ATTR const char *target_ssids[] = {
//    ".", // Test SSID
    "EMS", //
    "Axon", //
};

static DRAM_ATTR const target_oui_t target_ouis[] = {
    { {0x00, 0x25, 0xDF}, "AXON Enterprise" }, // Axon Enterprise. Probably only cops.
    { {0xD4, 0x2D, 0xC5}, "i-Pro" }, // I-PRO Body Cameras
    { {0x00, 0x23, 0xBD}, "Digital Ally" }, // Digital Ally. Body Cameras
    { {0x00, 0x14, 0x3E}, "AirLink" }, //
    { {0x28, 0xA3, 0x31}, "Sierra Wireless" }, //
    { {0x00, 0x30, 0x44}, "CradlePoint" }, //
    { {0x00, 0xE0, 0x1C}, "CradlePoint" }, //
    { {0xE8, 0x4E, 0x06}, "EDUP" }, //
    { {0x18, 0xee, 0x86}, "Inseego Wireless" }, //
    { {0x00, 0x1D, 0x96}, "WatchGuard Video" }, // Motorola in car cameras
    { {0x00, 0x04, 0x7d}, "Motorola Solutions" }, // Motorola in car cameras
    { {0x00, 0x18, 0x85}, "Motorola Solutions" }, // Motorola in car cameras
    { {0x00, 0x1f, 0x92}, "Motorola Solutions" }, // Motorola in car cameras
    { {0x4c, 0xcc, 0x34}, "Motorola Solutions" }, // Motorola in car cameras
};

// Mostly SSIDs but could also be bluetooth names.
static DRAM_ATTR const char *ignore_names[] = {
    "H2H", // FP protection. Stops common EMS false positive
    "problems", // FP protection. Stops common EMS false positive
    "systems", // FP protection. Stops common EMS false positive
    "not in use", // Mostly Raleigh Buses
    "Public WiFi", // FP. Public WiFi probably isn't a hit...
    "Public-WiFi", // FP. Public WiFi probably isn't a hit...
    "Bus", // FP.
    "GoRaleigh", // Raleigh buses... "Bus-GoRaleigh"
    "GoTriangle", // Triangle buses... "dddd-GoTriangle"
    "CTFCU", // Local business: "Carolinas Telco Federal Credit Union"
    "dewlanE", // Duke Energy?
    "ALLSystemsGo", // FP.
    "RAI-SIGNAGE", // FP. CradlePoint
    "IKE Free Wifi", // FP. Raleigh Interactive Kiosks. Cradlepoint
    "AMRED", // FP. American Red Cross. Cradlepoint
    "LFwireless", // FP. Life Fitness default SSID. EDUP.
    "WHUIS", // FP. Waffle House?
    "CO WiFi", // FP. Cookout WiFi
    "CO WiFi 5G", // FP. Cookout WiFi
    "ecoATM", // FP.
    "PrePass", // FP.
    "SaleemsFamily", // FP.
    "SprinterWiFi", // FP.
    "IncidentClear", // FP.
    "H&R Block", // FP.
    "Health Team", // FP.
    "Tunnel Hill", // FP.
    "PureTech", // FP.
    "NiFleet", // FP.
    "Penske", // FP.
    "Tesla", // FP.
    "Drivewyze", // FP.
    "CIS-RX", // FP.
    "GoEnergy", // FP.
    "AVIT", // FP.
    "JimmyJohns", // FP.
    "Transit", // FP.
    "Rivian", // FP.
    "Clemson", // FP.
    "MeterTech" // FP.
};

const int num_target_ssids = sizeof(target_ssids) / sizeof(target_ssids[0]);
const int num_target_ble_names = sizeof(target_ble_names) / sizeof(target_ble_names[0]);
const int num_target_ouis = sizeof(target_ouis) / sizeof(target_ouis[0]);
const int num_ignore_names = sizeof(ignore_names) / sizeof(ignore_names[0]);

typedef struct {
    const char *raw;
    uint8_t len;
    uint8_t first_lower;
} fast_pattern_t;

static DRAM_ATTR uint8_t tolower_lut[256];
static DRAM_ATTR fast_pattern_t target_ssid_pats[sizeof(target_ssids) / sizeof(target_ssids[0])];
static DRAM_ATTR fast_pattern_t target_ble_pats[sizeof(target_ble_names) / sizeof(target_ble_names[0])];
static DRAM_ATTR fast_pattern_t ignore_pats[sizeof(ignore_names) / sizeof(ignore_names[0])];

static void init_pattern_array(const char *const *src, fast_pattern_t *dst, int count) {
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

static inline bool IRAM_ATTR is_target_mac(const uint8_t *mac) {
    if ((mac[1] == 0x30 && mac[2] == 0x44 && (mac[0] == 0x00 || (mac[0] & 0x02))) || // Cradlepoint Base
        (mac[1] == 0xE0 && mac[2] == 0x1C && (mac[0] == 0x00 || (mac[0] & 0x02))) || // Cradlepoint Base 2
        (mac[1] == 0xA3 && mac[2] == 0x31 && (mac[0] == 0x28 || (mac[0] & 0x02))) || // Sierra Wireless Base
        (mac[1] == 0x14 && mac[2] == 0x3E && (mac[0] == 0x00 || (mac[0] & 0x02)))) { // Airlink Base
        return true;
    }
    for (int i = 0; i < num_target_ouis; i++) {
        const uint8_t *oui = target_ouis[i].oui;
        if (mac[0] == oui[0] && mac[1] == oui[1] && mac[2] == oui[2]) {
            return true;
        }
    }
    return false;
}

static const char *get_mac_vendor(const uint8_t *mac, const char *fallback) {
    if ((mac[1] == 0x30 && mac[2] == 0x44) || (mac[1] == 0xE0 && mac[2] == 0x1C)) {
        return "CradlePoint vMAC";
    } else if (mac[1] == 0xA3 && mac[2] == 0x31) {
        return "Sierra W vMAC";
    } else if (mac[1] == 0x14 && mac[2] == 0x3E) {
        return "AirLink vMAC";
    }
    for (int j = 0; j < num_target_ouis; j++) {
        if (memcmp(mac, target_ouis[j].oui, 3) == 0) {
            return target_ouis[j].description;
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

static SemaphoreHandle_t data_mutex = NULL;
static SemaphoreHandle_t gps_mutex = NULL;
static SemaphoreHandle_t spiffs_mutex = NULL;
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
        static const uint8_t init_cmds[] = {
            0x00,
            0xAE, 0xD5, 0x80, 0xA8, 0x3F, 0xD3, 0x00, 0x40,
            0x8D, 0x14, 0x20, 0x02, 0xA1, 0xC8, 0xDA, 0x12,
            0x81, 0xFF, 0xD9, 0xF1, 0xDB, 0x40, 0xA4, 0xA6, 0xAF
        };
        i2c_master_write_to_device(I2C_MASTER_NUM, OLED_ADDR, init_cmds, sizeof(init_cmds), pdMS_TO_TICKS(100));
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
            if (xSemaphoreTake(oled_mutex, portMAX_DELAY)) {
                strlcpy(l1, oled_line1, sizeof(l1));
                strlcpy(l2, oled_line2, sizeof(l2));
                strlcpy(l3, oled_line3, sizeof(l3));
                xSemaphoreGive(oled_mutex);

                if (strcmp(l1, "WAITING FOR") == 0 && gps_hardware_detected) {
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
    if (spiffs_mutex) xSemaphoreTake(spiffs_mutex, portMAX_DELAY);
    FILE* f = fopen("/spiffs/targets.txt", "r");
    if (f == NULL) {
        if (spiffs_mutex) xSemaphoreGive(spiffs_mutex);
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
    if (spiffs_mutex) xSemaphoreGive(spiffs_mutex);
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

static void spiffs_log_task(void *pvParameters) {
    log_entry_t entry;
    while (1) {
        if (xQueueReceive(log_queue, &entry, portMAX_DELAY) == pdTRUE) {
            if (xSemaphoreTake(spiffs_mutex, portMAX_DELAY)) {
                FILE *f = fopen("/spiffs/targets.txt", "a");
                if (f != NULL) {
                    write_log_entry_to_stream(f, &entry);
                    while (xQueueReceive(log_queue, &entry, 0) == pdTRUE) {
                        write_log_entry_to_stream(f, &entry);
                    }
                    fclose(f);
                }
                xSemaphoreGive(spiffs_mutex);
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
        gpio_set_level(BUZZER_PIN, 1);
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

        // Queue disk writes asynchronously for low-priority spiffs_log_task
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
                        gpio_set_level(LED_PIN, 0); // Blink LED on GPS lock
                        vTaskDelay(pdMS_TO_TICKS(50));
                        gpio_set_level(LED_PIN, 1);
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
    for (int i = 0; i < beeps; i++) {
        gpio_set_level(BUZZER_PIN, 1);
        gpio_set_level(LED_PIN, 0);
        vTaskDelay(pdMS_TO_TICKS(150));
        gpio_set_level(BUZZER_PIN, 0);
        gpio_set_level(LED_PIN, 1);
        vTaskDelay(pdMS_TO_TICKS(150));
    }
}

static TaskHandle_t monitor_print_task_handle = NULL;

void terminal_monitor_task(void *pvParameters) {
    setvbuf(stdin, NULL, _IONBF, 0);
    while (1) {
        int c = fgetc(stdin);
        if (c == 'P' || c == 'p') {
            if (monitor_print_task_handle != NULL) {
                vTaskSuspend(monitor_print_task_handle);
            }
            print_text_log_to_console();
            if (monitor_print_task_handle != NULL) {
                vTaskResume(monitor_print_task_handle);
            }
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}

/* ========================================================================== *
 * ENTRY                                                                      *
 * ========================================================================== */

void app_main(void) {
    ESP_ERROR_CHECK(nvs_flash_init());

    esp_vfs_spiffs_conf_t conf = { .base_path = "/spiffs", .partition_label = NULL, .max_files = 5, .format_if_mount_failed = true };
    esp_vfs_spiffs_register(&conf);

    // Clear logged targets on boot
    //remove("/spiffs/targets.txt");

    // print_text_log_to_console();

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    data_mutex = xSemaphoreCreateMutex();
    gps_mutex = xSemaphoreCreateMutex();
    oled_mutex = xSemaphoreCreateMutex();
    spiffs_mutex = xSemaphoreCreateMutex();
    log_queue = xQueueCreate(16, sizeof(log_entry_t));

    init_target_tables();
    init_oled();

    xTaskCreate(oled_task, "oled_task", 2560, NULL, 9, &oled_task_handle);
    xTaskCreate(buzzer_task, "buzzer_task", 1536, NULL, 8, &buzzer_task_handle);
    xTaskCreate(alert_task, "alert_task", 2560, NULL, 10, &alert_task_handle);
    xTaskCreate(spiffs_log_task, "spiffs_log", 3584, NULL, 2, NULL);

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

    xTaskCreate(gps_task, "gps_task", 3072, NULL, 5, NULL);
    xTaskCreate(wifi_channel_hopper, "wifi_hop", 1536, NULL, 5, NULL);
    xTaskCreate(monitor_print_task, "printer", 3072, NULL, 4, &monitor_print_task_handle);
    xTaskCreate(terminal_monitor_task, "term_mon", 3072, NULL, 4, NULL);

    boot_beep(3);
}
