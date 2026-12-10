#pragma once

#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#define EXTERNAL_LED_STRING_COUNT 2
#define LED_STRING_MAXIMUM_PHYSICAL_LENGTH 2048

typedef struct {
    uint8_t red;
    uint8_t green;
    uint8_t blue;
    uint8_t intensity_percent;
} led_pixel_settings_t;

esp_err_t led_controller_start(void);
esp_err_t led_controller_preview_pixel(size_t string_number, size_t led_number,
                                       const led_pixel_settings_t *settings);
esp_err_t led_controller_save_settings(void);
esp_err_t led_controller_get_pixel(size_t string_number, size_t led_number,
                                   led_pixel_settings_t *settings);
size_t led_controller_get_string_length(size_t string_number);


// Set one uniform color, clearing any LEDs removed when the string shrinks.
esp_err_t led_controller_set_string(size_t string_number, size_t length, const led_pixel_settings_t *settings);
