#include "display_manager.h"
#include "uart_manager.h"
#include "adc_manager.h"
#include "storage_manager.h"
#include "network_manager.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lvgl.h"
#include "ST7789.h"
#include "RGB.h"
#include "config.h"
#include <stdio.h>
#include <string.h>

static const char* TAG = "DISPLAY_MGR";

// Display Manager State
typedef struct {
    bool initialized;
    bool running;
    TaskHandle_t display_task;
    display_mode_t current_mode;
    uint64_t last_update;
    uint32_t update_counter;

    // Separate screens for each mode
    lv_obj_t* status_screen;
    lv_obj_t* data_screen;
    lv_obj_t* network_screen;
    lv_obj_t* config_screen;
    lv_obj_t* uart_traffic_screen;

    // Labels for each screen
    lv_obj_t* status_labels[DISPLAY_MAX_STATUS_ITEMS];
    lv_obj_t* data_labels[DISPLAY_MAX_DATA_ITEMS];
    lv_obj_t* network_labels[DISPLAY_MAX_STATUS_ITEMS];
    lv_obj_t* config_labels[DISPLAY_MAX_STATUS_ITEMS];
    lv_obj_t* uart_labels[DISPLAY_MAX_DATA_ITEMS];
} display_manager_state_t;

static display_manager_state_t g_display_manager = {0};

// LED Status Patterns
typedef struct {
    uint8_t red;
    uint8_t green;
    uint8_t blue;
    uint32_t duration_ms;
} led_pattern_t;

static const led_pattern_t led_patterns[] = {
    [LED_STATUS_INIT]       = {255, 255, 0,   500},  // Yellow - Initializing
    [LED_STATUS_RUNNING]    = {0,   255, 0,   1000}, // Green - Running
    [LED_STATUS_ERROR]      = {255, 0,   0,   250},  // Red - Error
    [LED_STATUS_WIFI_CONN]  = {0,   0,   255, 100},  // Blue - WiFi connecting
    [LED_STATUS_DATA_ACT]   = {0,   255, 255, 50},   // Cyan - Data activity
};

// Display update task
static void display_task(void* pvParameters) {
    ESP_LOGI(TAG, "Display task started");

    TickType_t last_wake_time = xTaskGetTickCount();
    system_config_t* config = config_get_instance();

    while (g_display_manager.running) {
        // Update display based on current mode
        switch (g_display_manager.current_mode) {
            case DISPLAY_MODE_STATUS:
                display_manager_update_status_screen();
                break;

            case DISPLAY_MODE_DATA:
                display_manager_update_data_screen();
                break;

            case DISPLAY_MODE_NETWORK:
                display_manager_update_network_screen();
                break;

            case DISPLAY_MODE_CONFIG:
                display_manager_update_config_screen();
                break;

            case DISPLAY_MODE_UART_TRAFFIC:
                display_manager_update_uart_traffic_screen();
                break;

            case DISPLAY_MODE_OFF:
                // Display is off, just update LED
                break;

            default:
                g_display_manager.current_mode = DISPLAY_MODE_STATUS;
                break;
        }

        // Update LED status
        display_manager_update_led_status();

        g_display_manager.update_counter++;
        g_display_manager.last_update = esp_timer_get_time();

        // Wait for next update
        vTaskDelayUntil(&last_wake_time, pdMS_TO_TICKS(config->display_config.refresh_rate_ms));
    }

    ESP_LOGI(TAG, "Display task stopped");
    vTaskDelete(NULL);
}

esp_err_t display_manager_init(void) {
    if (g_display_manager.initialized) {
        ESP_LOGW(TAG, "Display Manager already initialized");
        return ESP_OK;
    }

    ESP_LOGI(TAG, "Initializing Display Manager");

    // Initialize display state
    g_display_manager.current_mode = DISPLAY_MODE_STATUS;
    g_display_manager.last_update = 0;
    g_display_manager.update_counter = 0;

    // Create separate screens for each mode
    ESP_LOGI(TAG, "Creating STATUS screen");
    g_display_manager.status_screen = lv_obj_create(NULL);
    display_manager_create_status_screen();

    ESP_LOGI(TAG, "Creating DATA screen");
    g_display_manager.data_screen = lv_obj_create(NULL);
    display_manager_create_data_screen();

    ESP_LOGI(TAG, "Creating NETWORK screen");
    g_display_manager.network_screen = lv_obj_create(NULL);
    display_manager_create_network_screen();

    ESP_LOGI(TAG, "Creating CONFIG screen");
    g_display_manager.config_screen = lv_obj_create(NULL);
    display_manager_create_config_screen();

    ESP_LOGI(TAG, "Creating UART TRAFFIC screen");
    g_display_manager.uart_traffic_screen = lv_obj_create(NULL);
    display_manager_create_uart_traffic_screen();

    // Load the initial screen (STATUS)
    lv_scr_load(g_display_manager.status_screen);

    g_display_manager.initialized = true;
    ESP_LOGI(TAG, "Display Manager initialized with %d screens", 5);

    return ESP_OK;
}

esp_err_t display_manager_start(void) {
    if (!g_display_manager.initialized) {
        return ESP_ERR_INVALID_STATE;
    }

    if (g_display_manager.running) {
        ESP_LOGW(TAG, "Display Manager already running");
        return ESP_OK;
    }

    ESP_LOGI(TAG, "Starting Display Manager");

    // Set initial LED status
    display_manager_set_led_status(LED_STATUS_INIT);

    // Set running flag before creating task to avoid race condition
    g_display_manager.running = true;

    // Create display task
    BaseType_t ret = xTaskCreate(display_task, "display_task", 4096, NULL, 3, &g_display_manager.display_task);
    if (ret != pdPASS) {
        ESP_LOGE(TAG, "Failed to create display task");
        g_display_manager.running = false;  // Reset on failure
        return ESP_ERR_NO_MEM;
    }

    ESP_LOGI(TAG, "Display Manager started");

    return ESP_OK;
}

esp_err_t display_manager_update_status_screen(void) {
    char buffer[64];

    // Always update status screen content (regardless of current mode)

    // System status
    snprintf(buffer, sizeof(buffer), "System: Running");
    if (g_display_manager.status_labels[0]) {
        lv_label_set_text(g_display_manager.status_labels[0], buffer);
    }

    // WiFi status
    if (network_manager_is_wifi_connected()) {
        snprintf(buffer, sizeof(buffer), "WiFi: Connected");
    } else {
        snprintf(buffer, sizeof(buffer), "WiFi: Disconnected");
    }
    if (g_display_manager.status_labels[1]) {
        lv_label_set_text(g_display_manager.status_labels[1], buffer);
    }

    // Storage status
    if (storage_manager_is_running()) {
        snprintf(buffer, sizeof(buffer), "Storage: Active");
    } else {
        snprintf(buffer, sizeof(buffer), "Storage: Inactive");
    }
    lv_label_set_text(g_display_manager.status_labels[2], buffer);

    // Memory status
    uint32_t free_heap = esp_get_free_heap_size();
    snprintf(buffer, sizeof(buffer), "Heap: %lu KB", free_heap / 1024);
    lv_label_set_text(g_display_manager.status_labels[3], buffer);

    // Uptime
    uint64_t uptime_sec = esp_timer_get_time() / 1000000;
    snprintf(buffer, sizeof(buffer), "Uptime: %llu s", uptime_sec);
    lv_label_set_text(g_display_manager.status_labels[4], buffer);

    return ESP_OK;
}

esp_err_t display_manager_update_data_screen(void) {
    char buffer[64];
    int label_index = 0;

    // Always update data screen content (regardless of current mode)

    // ADC data (prioritize ADC readings for data screen)
    for (int i = 0; i < CONFIG_ADC_CHANNEL_COUNT && label_index < DISPLAY_MAX_DATA_ITEMS; i++) {
        if (adc_manager_is_channel_enabled(i)) {
            float voltage;
            if (adc_manager_get_instant_reading(i, &voltage) == ESP_OK) {
                snprintf(buffer, sizeof(buffer), "ADC%d: %.2fV", i, voltage);
                if (g_display_manager.data_labels[label_index]) {
                    lv_label_set_text(g_display_manager.data_labels[label_index], buffer);
                }
                label_index++;
            }
        }
    }

    // UART data status
    for (int i = 0; i < CONFIG_UART_PORT_COUNT && label_index < DISPLAY_MAX_DATA_ITEMS; i++) {
        if (uart_manager_is_channel_active(i)) {
            uart_stats_t stats;
            if (uart_manager_get_stats(i, &stats) == ESP_OK) {
                snprintf(buffer, sizeof(buffer), "UART%d: %lu pkt", i, stats.total_packets);
                if (g_display_manager.data_labels[label_index]) {
                    lv_label_set_text(g_display_manager.data_labels[label_index], buffer);
                }
                label_index++;
            }
        }
    }

    // Clear unused labels
    for (int i = label_index; i < DISPLAY_MAX_DATA_ITEMS; i++) {
        lv_label_set_text(g_display_manager.data_labels[i], "");
    }

    return ESP_OK;
}

esp_err_t display_manager_update_network_screen(void) {
    char buffer[80];
    int label_index = 0;

    // Debug: Check if we're being called
    static uint32_t update_count = 0;
    update_count++;
    if (update_count % 10 == 1) {  // Log every 10th update to avoid spam
        ESP_LOGI(TAG, "Network screen update #%lu", update_count);
    }

    // Simple test: Set first label to a test message
    if (g_display_manager.network_labels[0]) {
        lv_label_set_text(g_display_manager.network_labels[0], "TEST: Network Update Working");
        if (update_count % 10 == 1) {
            ESP_LOGI(TAG, "Set test message on label 0");
        }
    } else {
        ESP_LOGE(TAG, "Network label 0 is NULL!");
    }

    if (network_manager_is_wifi_connected()) {
        // Get WiFi AP info for SSID and RSSI
        wifi_ap_record_t ap_info;
        esp_err_t ret = esp_wifi_sta_get_ap_info(&ap_info);

        if (ret == ESP_OK) {
            // 1. Network SSID
            snprintf(buffer, sizeof(buffer), "SSID: %.25s", (char*)ap_info.ssid);
            if (g_display_manager.network_labels[label_index]) {
                lv_label_set_text(g_display_manager.network_labels[label_index], buffer);
                if (update_count % 10 == 1) {
                    ESP_LOGI(TAG, "Set label %d: %s", label_index, buffer);
                }
            } else {
                ESP_LOGE(TAG, "Network label %d is NULL!", label_index);
            }
            label_index++;

            // 2. RSSI (Signal Strength)
            int rssi_percent = 100 + ap_info.rssi + 30; // Convert dBm to rough percentage
            if (rssi_percent > 100) rssi_percent = 100;
            if (rssi_percent < 0) rssi_percent = 0;
            snprintf(buffer, sizeof(buffer), "RSSI: %ddBm (%d%%)", ap_info.rssi, rssi_percent);
            if (g_display_manager.network_labels[label_index]) {
                lv_label_set_text(g_display_manager.network_labels[label_index], buffer);
            }
            label_index++;
        } else {
            // WiFi connected but can't get AP info
            snprintf(buffer, sizeof(buffer), "SSID: Connected");
            if (g_display_manager.network_labels[label_index]) {
                lv_label_set_text(g_display_manager.network_labels[label_index], buffer);
            }
            label_index++;

            snprintf(buffer, sizeof(buffer), "RSSI: Unknown");
            if (g_display_manager.network_labels[label_index]) {
                lv_label_set_text(g_display_manager.network_labels[label_index], buffer);
            }
            label_index++;
        }

        // 3. Device IP Address
        char ip_str[16];
        if (network_manager_get_ip_info(ip_str, sizeof(ip_str)) == ESP_OK) {
            snprintf(buffer, sizeof(buffer), "IP: %s", ip_str);
        } else {
            snprintf(buffer, sizeof(buffer), "IP: Unavailable");
        }
        if (g_display_manager.network_labels[label_index]) {
            lv_label_set_text(g_display_manager.network_labels[label_index], buffer);
        }
        label_index++;

    } else {
        // WiFi not connected
        snprintf(buffer, sizeof(buffer), "WiFi: Disconnected");
        if (g_display_manager.network_labels[label_index]) {
            lv_label_set_text(g_display_manager.network_labels[label_index], buffer);
        }
        label_index++;

        snprintf(buffer, sizeof(buffer), "SSID: N/A");
        if (g_display_manager.network_labels[label_index]) {
            lv_label_set_text(g_display_manager.network_labels[label_index], buffer);
        }
        label_index++;

        snprintf(buffer, sizeof(buffer), "IP: N/A");
        if (g_display_manager.network_labels[label_index]) {
            lv_label_set_text(g_display_manager.network_labels[label_index], buffer);
        }
        label_index++;
    }

    // 4. Device MAC Address
    uint8_t mac[6];
    esp_err_t mac_ret = esp_wifi_get_mac(WIFI_IF_STA, mac);
    if (mac_ret == ESP_OK) {
        snprintf(buffer, sizeof(buffer), "MAC: %02X:%02X:%02X:%02X:%02X:%02X",
                mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    } else {
        snprintf(buffer, sizeof(buffer), "MAC: Unavailable");
    }
    if (g_display_manager.network_labels[label_index]) {
        lv_label_set_text(g_display_manager.network_labels[label_index], buffer);
    }
    label_index++;

    // 5. Network Statistics - Total bytes uploaded/downloaded
    network_stats_t stats;
    if (network_manager_get_stats(&stats) == ESP_OK) {
        snprintf(buffer, sizeof(buffer), "TX: %lu bytes", stats.bytes_sent);
        if (g_display_manager.network_labels[label_index]) {
            lv_label_set_text(g_display_manager.network_labels[label_index], buffer);
        }
        label_index++;

        snprintf(buffer, sizeof(buffer), "RX: %lu bytes", stats.bytes_received);
        if (g_display_manager.network_labels[label_index]) {
            lv_label_set_text(g_display_manager.network_labels[label_index], buffer);
        }
        label_index++;

        // 6. One additional field - HTTP Server Status
        if (network_manager_is_http_server_running()) {
            snprintf(buffer, sizeof(buffer), "HTTP: Running (%lu req)", stats.api_requests);
        } else {
            snprintf(buffer, sizeof(buffer), "HTTP: Stopped");
        }
        if (g_display_manager.network_labels[label_index]) {
            lv_label_set_text(g_display_manager.network_labels[label_index], buffer);
        }
        label_index++;
    }

    return ESP_OK;
}

esp_err_t display_manager_update_config_screen(void) {
    char buffer[64];
    system_config_t* config = config_get_instance();

    // Device info
    snprintf(buffer, sizeof(buffer), "Device: %s", config->device_name);
    lv_label_set_text(g_display_manager.config_labels[0], buffer);

    // UART configuration
    snprintf(buffer, sizeof(buffer), "UART0: %lu baud", config->uart_config[0].baud_rate);
    lv_label_set_text(g_display_manager.config_labels[1], buffer);

    snprintf(buffer, sizeof(buffer), "UART1: %lu baud", config->uart_config[1].baud_rate);
    lv_label_set_text(g_display_manager.config_labels[2], buffer);

    // ADC configuration
    snprintf(buffer, sizeof(buffer), "ADC Rate: %d Hz", config->adc_config[0].sample_rate_hz);
    lv_label_set_text(g_display_manager.config_labels[3], buffer);

    // WiFi configuration
    snprintf(buffer, sizeof(buffer), "WiFi: %s", config->wifi_config.ssid);
    lv_label_set_text(g_display_manager.config_labels[4], buffer);

    // Display configuration
    snprintf(buffer, sizeof(buffer), "Brightness: %d%%", config->display_config.brightness);
    lv_label_set_text(g_display_manager.config_labels[5], buffer);

    return ESP_OK;
}

esp_err_t display_manager_update_uart_traffic_screen(void) {
    char buffer[64];
    int label_index = 0;

    // Clear existing labels first
    for (int i = 0; i < DISPLAY_MAX_DATA_ITEMS; i++) {
        if (g_display_manager.uart_labels[i]) {
            lv_label_set_text(g_display_manager.uart_labels[i], "");
        }
    }

    // UART traffic statistics
    for (int i = 0; i < CONFIG_UART_PORT_COUNT && label_index < DISPLAY_MAX_DATA_ITEMS; i++) {
        if (uart_manager_is_channel_active(i)) {
            uart_stats_t stats;
            if (uart_manager_get_stats(i, &stats) == ESP_OK) {
                // Show packets and bytes
                snprintf(buffer, sizeof(buffer), "UART%d: %lu pkt, %lu B",
                        i, stats.total_packets, stats.total_bytes);
                lv_label_set_text(g_display_manager.uart_labels[label_index++], buffer);

                // Show recent activity
                if (label_index < DISPLAY_MAX_DATA_ITEMS) {
                    snprintf(buffer, sizeof(buffer), "  Last: %lu ms ago",
                            (uint32_t)((esp_timer_get_time() - stats.last_packet_time) / 1000));
                    lv_label_set_text(g_display_manager.uart_labels[label_index++], buffer);
                }
            }
        } else {
            // Show inactive channels
            if (label_index < DISPLAY_MAX_DATA_ITEMS) {
                snprintf(buffer, sizeof(buffer), "UART%d: Inactive", i);
                lv_label_set_text(g_display_manager.uart_labels[label_index++], buffer);
            }
        }
    }

    // Show available data in buffers
    if (label_index < DISPLAY_MAX_DATA_ITEMS) {
        uint32_t total_available = 0;
        for (int i = 0; i < CONFIG_UART_PORT_COUNT; i++) {
            total_available += uart_manager_get_available_data(i);
        }
        snprintf(buffer, sizeof(buffer), "Buffer: %lu bytes", total_available);
        lv_label_set_text(g_display_manager.uart_labels[label_index++], buffer);
    }

    return ESP_OK;
}

esp_err_t display_manager_set_led_status(led_status_t status) {
    if (status >= sizeof(led_patterns) / sizeof(led_patterns[0])) {
        return ESP_ERR_INVALID_ARG;
    }

    const led_pattern_t* pattern = &led_patterns[status];

    // Set RGB LED color (using existing RGB functions)
    Set_RGB(pattern->red, pattern->green, pattern->blue);

    return ESP_OK;
}

esp_err_t display_manager_update_led_status(void) {
    // Determine current system status and set LED accordingly
    led_status_t status = LED_STATUS_RUNNING;

    if (!network_manager_is_wifi_connected()) {
        status = LED_STATUS_WIFI_CONN;
    } else if (adc_manager_get_available_data() > 0 ||
               uart_manager_get_available_data(0) > 0 ||
               uart_manager_get_available_data(1) > 0 ||
               uart_manager_get_available_data(2) > 0) {
        status = LED_STATUS_DATA_ACT;
    }

    return display_manager_set_led_status(status);
}

esp_err_t display_manager_set_mode(display_mode_t mode) {
    if (mode > DISPLAY_MODE_OFF) {
        return ESP_ERR_INVALID_ARG;
    }

    display_mode_t old_mode = g_display_manager.current_mode;
    g_display_manager.current_mode = mode;

    // Handle display power management
    system_config_t* config = config_get_instance();
    if (mode == DISPLAY_MODE_OFF) {
        BK_Light(0);  // Turn off backlight
        return ESP_OK;
    } else {
        BK_Light(config->display_config.brightness);
    }

    // Switch to the appropriate screen if mode changed
    if (old_mode != mode) {
        lv_obj_t* target_screen = NULL;

        switch (mode) {
            case DISPLAY_MODE_STATUS:
                target_screen = g_display_manager.status_screen;
                break;
            case DISPLAY_MODE_DATA:
                target_screen = g_display_manager.data_screen;
                break;
            case DISPLAY_MODE_NETWORK:
                target_screen = g_display_manager.network_screen;
                break;
            case DISPLAY_MODE_CONFIG:
                target_screen = g_display_manager.config_screen;
                break;
            case DISPLAY_MODE_UART_TRAFFIC:
                target_screen = g_display_manager.uart_traffic_screen;
                break;
            default:
                target_screen = g_display_manager.status_screen;
                break;
        }

        if (target_screen) {
            ESP_LOGI(TAG, "Loading screen for mode %d", mode);
            lv_scr_load(target_screen);
        }
    }

    ESP_LOGI(TAG, "Display mode changed to %d", mode);
    return ESP_OK;
}

display_mode_t display_manager_get_mode(void) {
    return g_display_manager.current_mode;
}

esp_err_t display_manager_set_brightness(uint8_t brightness) {
    if (brightness > 100) {
        return ESP_ERR_INVALID_ARG;
    }

    BK_Light(brightness);

    // Update configuration
    system_config_t* config = config_get_instance();
    config->display_config.brightness = brightness;
    config_save_to_nvs(config);

    ESP_LOGI(TAG, "Display brightness set to %d%%", brightness);
    return ESP_OK;
}

esp_err_t display_manager_show_message(const char* title, const char* message, uint32_t duration_ms) {
    if (!title || !message) {
        return ESP_ERR_INVALID_ARG;
    }

    // Get current active screen
    lv_obj_t* current_screen = lv_scr_act();

    // Clear screen
    lv_obj_clean(current_screen);

    // Create title label
    lv_obj_t* title_label = lv_label_create(current_screen);
    lv_obj_set_pos(title_label, 10, 10);
    lv_obj_set_size(title_label, 150, 30);
    lv_label_set_text(title_label, title);
    lv_obj_set_style_text_color(title_label, lv_color_white(), 0);

    // Create message label
    lv_obj_t* msg_label = lv_label_create(current_screen);
    lv_obj_set_pos(msg_label, 10, 50);
    lv_obj_set_size(msg_label, 150, 100);
    lv_label_set_text(msg_label, message);
    lv_label_set_long_mode(msg_label, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_color(msg_label, lv_color_white(), 0);

    // Force display update
    lv_refr_now(NULL);

    // Wait for duration if specified
    if (duration_ms > 0) {
        vTaskDelay(pdMS_TO_TICKS(duration_ms));

        // Restore the current mode screen
        display_manager_set_mode(g_display_manager.current_mode);
    }

    return ESP_OK;
}



esp_err_t display_manager_create_status_screen(void) {
    if (!g_display_manager.status_screen) {
        ESP_LOGE(TAG, "Status screen not created");
        return ESP_ERR_INVALID_STATE;
    }

    // Set background color to match ADC screen (dark blue)
    lv_obj_set_style_bg_color(g_display_manager.status_screen, lv_color_hex(0x003a57), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(g_display_manager.status_screen, LV_OPA_COVER, LV_PART_MAIN);

    // Create title
    lv_obj_t* title = lv_label_create(g_display_manager.status_screen);
    lv_obj_set_pos(title, 10, 5);
    lv_obj_set_size(title, 200, 20);
    lv_label_set_text(title, "=== SYSTEM STATUS ===");
    lv_obj_set_style_text_color(title, lv_color_hex(0x00ffff), 0);  // Cyan like ADC screen

    // Create status labels
    for (int i = 0; i < DISPLAY_MAX_STATUS_ITEMS; i++) {
        g_display_manager.status_labels[i] = lv_label_create(g_display_manager.status_screen);
        lv_obj_set_pos(g_display_manager.status_labels[i], 10, 30 + (i * 25));
        lv_obj_set_size(g_display_manager.status_labels[i], 200, 20);
        lv_label_set_text(g_display_manager.status_labels[i], "");
        lv_obj_set_style_text_color(g_display_manager.status_labels[i], lv_color_white(), 0);
    }

    ESP_LOGI(TAG, "Status screen created with %d labels", DISPLAY_MAX_STATUS_ITEMS);
    return ESP_OK;
}

esp_err_t display_manager_create_data_screen(void) {
    if (!g_display_manager.data_screen) {
        ESP_LOGE(TAG, "Data screen not created");
        return ESP_ERR_INVALID_STATE;
    }

    // Set background color to match ADC screen (dark blue)
    lv_obj_set_style_bg_color(g_display_manager.data_screen, lv_color_hex(0x003a57), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(g_display_manager.data_screen, LV_OPA_COVER, LV_PART_MAIN);

    // Create title
    lv_obj_t* title = lv_label_create(g_display_manager.data_screen);
    lv_obj_set_pos(title, 10, 5);
    lv_obj_set_size(title, 200, 20);
    lv_label_set_text(title, "=== ADC READINGS ===");
    lv_obj_set_style_text_color(title, lv_color_hex(0x00ffff), 0);  // Cyan like ADC screen

    // Create data labels for ADC channels
    for (int i = 0; i < DISPLAY_MAX_DATA_ITEMS; i++) {
        g_display_manager.data_labels[i] = lv_label_create(g_display_manager.data_screen);
        lv_obj_set_pos(g_display_manager.data_labels[i], 10, 30 + (i * 20));
        lv_obj_set_size(g_display_manager.data_labels[i], 200, 18);
        lv_label_set_text(g_display_manager.data_labels[i], "");
        lv_obj_set_style_text_color(g_display_manager.data_labels[i], lv_color_white(), 0);
    }

    ESP_LOGI(TAG, "Data screen created with %d labels", DISPLAY_MAX_DATA_ITEMS);
    return ESP_OK;
}

esp_err_t display_manager_create_network_screen(void) {
    if (!g_display_manager.network_screen) {
        ESP_LOGE(TAG, "Network screen not created");
        return ESP_ERR_INVALID_STATE;
    }

    // Set background color to match ADC screen (dark blue)
    lv_obj_set_style_bg_color(g_display_manager.network_screen, lv_color_hex(0x003a57), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(g_display_manager.network_screen, LV_OPA_COVER, LV_PART_MAIN);

    // Create title
    lv_obj_t* title = lv_label_create(g_display_manager.network_screen);
    lv_obj_set_pos(title, 10, 5);
    lv_obj_set_size(title, 200, 20);
    lv_label_set_text(title, "=== NETWORK INFO ===");
    lv_obj_set_style_text_color(title, lv_color_hex(0x00ffff), 0);  // Cyan like ADC screen

    // Create network labels
    for (int i = 0; i < DISPLAY_MAX_STATUS_ITEMS; i++) {
        g_display_manager.network_labels[i] = lv_label_create(g_display_manager.network_screen);
        lv_obj_set_pos(g_display_manager.network_labels[i], 10, 30 + (i * 25));
        lv_obj_set_size(g_display_manager.network_labels[i], 200, 20);
        lv_label_set_text(g_display_manager.network_labels[i], "");
        lv_obj_set_style_text_color(g_display_manager.network_labels[i], lv_color_white(), 0);
    }

    ESP_LOGI(TAG, "Network screen created with %d labels", DISPLAY_MAX_STATUS_ITEMS);
    return ESP_OK;
}

esp_err_t display_manager_create_config_screen(void) {
    if (!g_display_manager.config_screen) {
        ESP_LOGE(TAG, "Config screen not created");
        return ESP_ERR_INVALID_STATE;
    }

    // Set background color to match ADC screen (dark blue)
    lv_obj_set_style_bg_color(g_display_manager.config_screen, lv_color_hex(0x003a57), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(g_display_manager.config_screen, LV_OPA_COVER, LV_PART_MAIN);

    // Create title
    lv_obj_t* title = lv_label_create(g_display_manager.config_screen);
    lv_obj_set_pos(title, 10, 5);
    lv_obj_set_size(title, 200, 20);
    lv_label_set_text(title, "=== CONFIGURATION ===");
    lv_obj_set_style_text_color(title, lv_color_hex(0x00ffff), 0);  // Cyan like ADC screen

    // Create config labels
    for (int i = 0; i < DISPLAY_MAX_STATUS_ITEMS; i++) {
        g_display_manager.config_labels[i] = lv_label_create(g_display_manager.config_screen);
        lv_obj_set_pos(g_display_manager.config_labels[i], 10, 30 + (i * 25));
        lv_obj_set_size(g_display_manager.config_labels[i], 200, 20);
        lv_label_set_text(g_display_manager.config_labels[i], "");
        lv_obj_set_style_text_color(g_display_manager.config_labels[i], lv_color_white(), 0);
    }

    ESP_LOGI(TAG, "Config screen created with %d labels", DISPLAY_MAX_STATUS_ITEMS);
    return ESP_OK;
}

esp_err_t display_manager_create_uart_traffic_screen(void) {
    if (!g_display_manager.uart_traffic_screen) {
        ESP_LOGE(TAG, "UART traffic screen not created");
        return ESP_ERR_INVALID_STATE;
    }

    // Set background color to match ADC screen (dark blue)
    lv_obj_set_style_bg_color(g_display_manager.uart_traffic_screen, lv_color_hex(0x003a57), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(g_display_manager.uart_traffic_screen, LV_OPA_COVER, LV_PART_MAIN);

    // Create title
    lv_obj_t* title = lv_label_create(g_display_manager.uart_traffic_screen);
    lv_obj_set_pos(title, 10, 5);
    lv_obj_set_size(title, 200, 20);
    lv_label_set_text(title, "=== UART TRAFFIC ===");
    lv_obj_set_style_text_color(title, lv_color_hex(0x00ffff), 0);  // Cyan like ADC screen

    // Create UART traffic labels
    for (int i = 0; i < DISPLAY_MAX_DATA_ITEMS; i++) {
        g_display_manager.uart_labels[i] = lv_label_create(g_display_manager.uart_traffic_screen);
        lv_obj_set_pos(g_display_manager.uart_labels[i], 10, 30 + (i * 20));
        lv_obj_set_size(g_display_manager.uart_labels[i], 200, 18);
        lv_label_set_text(g_display_manager.uart_labels[i], "");
        lv_obj_set_style_text_color(g_display_manager.uart_labels[i], lv_color_white(), 0);
    }

    ESP_LOGI(TAG, "UART traffic screen created with %d labels", DISPLAY_MAX_DATA_ITEMS);
    return ESP_OK;
}

bool display_manager_is_running(void) {
    return g_display_manager.running;
}

esp_err_t display_manager_get_stats(uint32_t* update_count, uint64_t* last_update) {
    if (update_count) {
        *update_count = g_display_manager.update_counter;
    }
    if (last_update) {
        *last_update = g_display_manager.last_update;
    }
    return ESP_OK;
}
