#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"
#include "driver/gpio.h"

#ifdef __cplusplus
extern "C" {
#endif

// Button Manager Configuration
#define BUTTON_DEBOUNCE_TIME_MS     50      // Debounce time in milliseconds
#define BUTTON_LONG_PRESS_TIME_MS   1000    // Long press threshold in milliseconds
#define BUTTON_TASK_STACK_SIZE      2048    // Button task stack size
#define BUTTON_TASK_PRIORITY        5       // Button task priority

// Button Events
typedef enum {
    BUTTON_EVENT_NONE = 0,
    BUTTON_EVENT_PRESS,         // Short press
    BUTTON_EVENT_LONG_PRESS,    // Long press
    BUTTON_EVENT_RELEASE        // Button released
} button_event_t;

// Button callback function type
typedef void (*button_callback_t)(button_event_t event);

// Button Manager Functions
esp_err_t button_manager_init(gpio_num_t button_pin, button_callback_t callback);
esp_err_t button_manager_deinit(void);
esp_err_t button_manager_start(void);
esp_err_t button_manager_stop(void);

// Button State
bool button_manager_is_pressed(void);
bool button_manager_is_running(void);

// Convenience function for screen switching
esp_err_t button_manager_init_with_screen_switch(gpio_num_t button_pin);

#ifdef __cplusplus
}
#endif
