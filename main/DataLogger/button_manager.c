#include "button_manager.h"
#include "display_manager.h"
#include "config.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"

static const char* TAG = "BUTTON_MGR";

// Button Manager State
typedef struct {
    bool initialized;
    bool running;
    gpio_num_t button_pin;
    button_callback_t callback;
    TaskHandle_t button_task;
    QueueHandle_t button_queue;
    bool button_pressed;
    uint64_t press_start_time;
    bool long_press_triggered;
} button_manager_state_t;

static button_manager_state_t g_button_manager = {0};

// Internal button event structure
typedef struct {
    bool pressed;
    uint64_t timestamp;
} button_event_internal_t;

// Forward declarations
static void button_task(void* pvParameters);
static void IRAM_ATTR button_isr_handler(void* arg);
static void handle_screen_switch(button_event_t event);

esp_err_t button_manager_init(gpio_num_t button_pin, button_callback_t callback) {
    if (g_button_manager.initialized) {
        ESP_LOGW(TAG, "Button manager already initialized");
        return ESP_OK;
    }

    ESP_LOGI(TAG, "Initializing button manager on GPIO%d", button_pin);

    g_button_manager.button_pin = button_pin;
    g_button_manager.callback = callback;
    g_button_manager.button_pressed = false;
    g_button_manager.press_start_time = 0;
    g_button_manager.long_press_triggered = false;

    // Configure GPIO
    gpio_config_t io_conf = {
        .intr_type = GPIO_INTR_ANYEDGE,
        .mode = GPIO_MODE_INPUT,
        .pin_bit_mask = (1ULL << button_pin),
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .pull_up_en = GPIO_PULLUP_ENABLE
    };
    
    esp_err_t ret = gpio_config(&io_conf);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to configure GPIO: %s", esp_err_to_name(ret));
        return ret;
    }

    // Create button event queue
    g_button_manager.button_queue = xQueueCreate(10, sizeof(button_event_internal_t));
    if (g_button_manager.button_queue == NULL) {
        ESP_LOGE(TAG, "Failed to create button queue");
        return ESP_ERR_NO_MEM;
    }

    // Install GPIO ISR service
    ret = gpio_install_isr_service(0);
    if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "Failed to install GPIO ISR service: %s", esp_err_to_name(ret));
        vQueueDelete(g_button_manager.button_queue);
        return ret;
    }

    // Hook ISR handler for specific GPIO pin
    ret = gpio_isr_handler_add(button_pin, button_isr_handler, NULL);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to add GPIO ISR handler: %s", esp_err_to_name(ret));
        vQueueDelete(g_button_manager.button_queue);
        return ret;
    }

    g_button_manager.initialized = true;

    // Log initial button state for debugging
    int initial_level = gpio_get_level(button_pin);
    ESP_LOGI(TAG, "Button manager initialized successfully, initial GPIO%d level: %d", button_pin, initial_level);
    return ESP_OK;
}

esp_err_t button_manager_deinit(void) {
    if (!g_button_manager.initialized) {
        return ESP_OK;
    }

    ESP_LOGI(TAG, "Deinitializing button manager");

    // Stop the manager first
    button_manager_stop();

    // Remove ISR handler
    gpio_isr_handler_remove(g_button_manager.button_pin);

    // Delete queue
    if (g_button_manager.button_queue) {
        vQueueDelete(g_button_manager.button_queue);
        g_button_manager.button_queue = NULL;
    }

    g_button_manager.initialized = false;
    ESP_LOGI(TAG, "Button manager deinitialized");
    return ESP_OK;
}

esp_err_t button_manager_start(void) {
    if (!g_button_manager.initialized) {
        ESP_LOGE(TAG, "Button manager not initialized");
        return ESP_ERR_INVALID_STATE;
    }

    if (g_button_manager.running) {
        ESP_LOGW(TAG, "Button manager already running");
        return ESP_OK;
    }

    ESP_LOGI(TAG, "Starting button manager");

    // Set running flag BEFORE creating the task to avoid race condition
    g_button_manager.running = true;

    // Create button task
    BaseType_t ret = xTaskCreate(
        button_task,
        "button_task",
        BUTTON_TASK_STACK_SIZE,
        NULL,
        BUTTON_TASK_PRIORITY,
        &g_button_manager.button_task
    );

    if (ret != pdPASS) {
        ESP_LOGE(TAG, "Failed to create button task");
        g_button_manager.running = false;  // Reset flag on failure
        return ESP_ERR_NO_MEM;
    }
    ESP_LOGI(TAG, "Button manager started");
    return ESP_OK;
}

esp_err_t button_manager_stop(void) {
    if (!g_button_manager.running) {
        return ESP_OK;
    }

    ESP_LOGI(TAG, "Stopping button manager");

    g_button_manager.running = false;

    // Delete task
    if (g_button_manager.button_task) {
        vTaskDelete(g_button_manager.button_task);
        g_button_manager.button_task = NULL;
    }

    ESP_LOGI(TAG, "Button manager stopped");
    return ESP_OK;
}

bool button_manager_is_pressed(void) {
    return g_button_manager.button_pressed;
}

bool button_manager_is_running(void) {
    return g_button_manager.running;
}

// ISR handler for button press/release
static void IRAM_ATTR button_isr_handler(void* arg) {
    button_event_internal_t event;
    event.pressed = !gpio_get_level(g_button_manager.button_pin); // Active low
    event.timestamp = esp_timer_get_time();
    
    BaseType_t xHigherPriorityTaskWoken = pdFALSE;
    xQueueSendFromISR(g_button_manager.button_queue, &event, &xHigherPriorityTaskWoken);
    
    if (xHigherPriorityTaskWoken) {
        portYIELD_FROM_ISR();
    }
}

// Button task - handles debouncing and event generation
static void button_task(void* pvParameters) {
    button_event_internal_t event;
    uint64_t last_event_time = 0;
    
    ESP_LOGI(TAG, "Button task started");

    while (g_button_manager.running) {
        if (xQueueReceive(g_button_manager.button_queue, &event, pdMS_TO_TICKS(100)) == pdTRUE) {
            // Debounce check
            if ((event.timestamp - last_event_time) < (BUTTON_DEBOUNCE_TIME_MS * 1000)) {
                continue;
            }
            last_event_time = event.timestamp;

            if (event.pressed && !g_button_manager.button_pressed) {
                // Button press detected
                g_button_manager.button_pressed = true;
                g_button_manager.press_start_time = event.timestamp;
                g_button_manager.long_press_triggered = false;
                
                ESP_LOGI(TAG, "Button pressed");
                
                if (g_button_manager.callback) {
                    g_button_manager.callback(BUTTON_EVENT_PRESS);
                }
                
            } else if (!event.pressed && g_button_manager.button_pressed) {
                // Button release detected
                g_button_manager.button_pressed = false;
                uint64_t press_duration = event.timestamp - g_button_manager.press_start_time;
                
                ESP_LOGI(TAG, "Button released after %llu ms", press_duration / 1000);
                
                if (g_button_manager.callback) {
                    g_button_manager.callback(BUTTON_EVENT_RELEASE);
                }
            }
        }

        // Check for long press
        if (g_button_manager.button_pressed && !g_button_manager.long_press_triggered) {
            uint64_t current_time = esp_timer_get_time();
            uint64_t press_duration = current_time - g_button_manager.press_start_time;
            
            if (press_duration >= (BUTTON_LONG_PRESS_TIME_MS * 1000)) {
                g_button_manager.long_press_triggered = true;
                ESP_LOGI(TAG, "Long press detected");
                
                if (g_button_manager.callback) {
                    g_button_manager.callback(BUTTON_EVENT_LONG_PRESS);
                }
            }
        }
    }

    ESP_LOGI(TAG, "Button task ended");
    vTaskDelete(NULL);
}

// Default screen switching callback
static void handle_screen_switch(button_event_t event) {
    if (event == BUTTON_EVENT_PRESS) {
        // Get current display mode
        display_mode_t current_mode = display_manager_get_mode();
        display_mode_t next_mode;
        
        // Cycle through modes: STATUS -> DATA -> NETWORK -> UART_TRAFFIC -> STATUS
        switch (current_mode) {
            case DISPLAY_MODE_STATUS:
                next_mode = DISPLAY_MODE_DATA;
                break;
            case DISPLAY_MODE_DATA:
                next_mode = DISPLAY_MODE_NETWORK;
                break;
            case DISPLAY_MODE_NETWORK:
                next_mode = DISPLAY_MODE_UART_TRAFFIC;
                break;
            case DISPLAY_MODE_UART_TRAFFIC:
                next_mode = DISPLAY_MODE_STATUS;
                break;
            default:
                next_mode = DISPLAY_MODE_STATUS;
                break;
        }
        
        ESP_LOGI(TAG, "Switching from mode %d to mode %d", current_mode, next_mode);
        display_manager_set_mode(next_mode);
    }
}

// Initialize button manager with default screen switching behavior
esp_err_t button_manager_init_with_screen_switch(gpio_num_t button_pin) {
    return button_manager_init(button_pin, handle_screen_switch);
}
