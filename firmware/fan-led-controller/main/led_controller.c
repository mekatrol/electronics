#include "led_controller.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "driver/rmt_encoder.h"
#include "driver/rmt_tx.h"
#include "driver/spi_master.h"
#include "esp_check.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"
#include "sdkconfig.h"

#define RMT_RESOLUTION_HZ 10000000
#define RMT_MEMORY_SYMBOLS 48
#if CONFIG_LED_CONTROLLER_BOARD_ESP32_S3_ZERO
#define ONBOARD_LED_GPIO 21
#elif CONFIG_LED_CONTROLLER_BOARD_ESP32_C6_ZERO
#define ONBOARD_LED_GPIO 8
#else
#error "Select a supported controller board"
#endif
#define ONBOARD_SPI_CLOCK_HZ 2400000
#define REFRESH_MILLISECONDS 500
#define SETTINGS_NAMESPACE "led-pixels"
#define SETTINGS_VERSION 1

static const char *TAG = "led-controller-individual";

typedef struct {
    const char *name;
    int gpio_number;
    size_t length;
    led_pixel_settings_t pixels[LED_STRING_MAXIMUM_PHYSICAL_LENGTH];
#if CONFIG_LED_CONTROLLER_BOARD_ESP32_S3_ZERO
    rmt_channel_handle_t channel;
#endif
    rmt_encoder_handle_t encoder;
} external_string_t;

static external_string_t strings[EXTERNAL_LED_STRING_COUNT] = {
    {.name = "string-1", .gpio_number = CONFIG_LED_CONTROLLER_STRING_1_GPIO},
    {.name = "string-2", .gpio_number = CONFIG_LED_CONTROLLER_STRING_2_GPIO},
};
static led_pixel_settings_t onboard_pixel;
static SemaphoreHandle_t state_mutex;
static spi_device_handle_t onboard_spi;

static bool pixel_valid(const led_pixel_settings_t *pixel)
{
    return pixel != NULL && pixel->intensity_percent <= 100;
}

static esp_err_t initialize_string(external_string_t *string)
{
#if CONFIG_LED_CONTROLLER_BOARD_ESP32_S3_ZERO
    const rmt_tx_channel_config_t channel_config = {
        .gpio_num = string->gpio_number, .clk_src = RMT_CLK_SRC_DEFAULT,
        .resolution_hz = RMT_RESOLUTION_HZ, .mem_block_symbols = RMT_MEMORY_SYMBOLS,
        .trans_queue_depth = 1,
    };
    ESP_RETURN_ON_ERROR(rmt_new_tx_channel(&channel_config, &string->channel), TAG, "Could not create RMT channel for %s", string->name);
#endif
    const rmt_bytes_encoder_config_t encoder_config = {
        .bit0 = {.level0 = 1, .duration0 = 3, .level1 = 0, .duration1 = 9},
        .bit1 = {.level0 = 1, .duration0 = 9, .level1 = 0, .duration1 = 3},
        .flags.msb_first = true,
    };
    ESP_RETURN_ON_ERROR(rmt_new_bytes_encoder(&encoder_config, &string->encoder), TAG, "Could not create RMT encoder for %s", string->name);
#if CONFIG_LED_CONTROLLER_BOARD_ESP32_S3_ZERO
    return rmt_enable(string->channel);
#else
    return ESP_OK;
#endif
}

static esp_err_t initialize_onboard(void)
{
    const spi_bus_config_t bus = {
        .mosi_io_num = ONBOARD_LED_GPIO, .miso_io_num = -1, .sclk_io_num = -1,
        .quadwp_io_num = -1, .quadhd_io_num = -1, .max_transfer_sz = 16,
    };
    const spi_device_interface_config_t device = {
        .clock_speed_hz = ONBOARD_SPI_CLOCK_HZ, .mode = 0, .spics_io_num = -1, .queue_size = 1,
    };
    ESP_RETURN_ON_ERROR(spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_DISABLED), TAG, "Could not initialize onboard LED SPI bus");
    return spi_bus_add_device(SPI2_HOST, &device, &onboard_spi);
}

static esp_err_t transmit_onboard(void)
{
    const uint8_t rgb[] = {
        onboard_pixel.red * onboard_pixel.intensity_percent / 100,
        onboard_pixel.green * onboard_pixel.intensity_percent / 100,
        onboard_pixel.blue * onboard_pixel.intensity_percent / 100,
    };
    uint8_t encoded[9] = {0};
    size_t output_bit = 0;
    for (size_t byte = 0; byte < sizeof(rgb); byte++) {
        for (int bit = 7; bit >= 0; bit--) {
            const uint8_t symbol = (rgb[byte] & (1U << bit)) ? 0x6 : 0x4;
            for (int symbol_bit = 2; symbol_bit >= 0; symbol_bit--) {
                if (symbol & (1U << symbol_bit)) encoded[output_bit / 8] |= 1U << (7 - output_bit % 8);
                output_bit++;
            }
        }
    }
    spi_transaction_t transaction = {.length = sizeof(encoded) * 8, .tx_buffer = encoded};
    ESP_RETURN_ON_ERROR(spi_device_transmit(onboard_spi, &transaction), TAG, "Could not update onboard LED");
    vTaskDelay(pdMS_TO_TICKS(1));
    return ESP_OK;
}

static esp_err_t transmit_string(external_string_t *string)
{
    if (string->length == 0) return ESP_OK;
    uint8_t *frame = calloc(string->length, 3);
    ESP_RETURN_ON_FALSE(frame != NULL, ESP_ERR_NO_MEM, TAG, "Could not allocate frame for %s", string->name);
    for (size_t index = 0; index < string->length; index++) {
        const led_pixel_settings_t *pixel = &string->pixels[index];
        frame[index * 3] = pixel->green * pixel->intensity_percent / 100;
        frame[index * 3 + 1] = pixel->red * pixel->intensity_percent / 100;
        frame[index * 3 + 2] = pixel->blue * pixel->intensity_percent / 100;
    }
#if CONFIG_LED_CONTROLLER_BOARD_ESP32_C6_ZERO
    const rmt_tx_channel_config_t config = {
        .gpio_num = string->gpio_number, .clk_src = RMT_CLK_SRC_DEFAULT,
        .resolution_hz = RMT_RESOLUTION_HZ, .mem_block_symbols = RMT_MEMORY_SYMBOLS,
        .trans_queue_depth = 1,
    };
    rmt_channel_handle_t channel = NULL;
    esp_err_t result = rmt_new_tx_channel(&config, &channel);
    if (result == ESP_OK) result = rmt_enable(channel);
#else
    rmt_channel_handle_t channel = string->channel;
    esp_err_t result = ESP_OK;
#endif
    const rmt_transmit_config_t transmit_config = {.loop_count = 0};
    if (result == ESP_OK) result = rmt_transmit(channel, string->encoder, frame, string->length * 3, &transmit_config);
    if (result == ESP_OK) result = rmt_tx_wait_all_done(channel, portMAX_DELAY);
#if CONFIG_LED_CONTROLLER_BOARD_ESP32_C6_ZERO
    if (channel != NULL) {
        esp_err_t cleanup = rmt_disable(channel);
        if (result == ESP_OK) result = cleanup;
        cleanup = rmt_del_channel(channel);
        if (result == ESP_OK) result = cleanup;
    }
#endif
    free(frame);
    return result;
}

static void load_settings(void)
{
    nvs_handle_t storage;
    if (nvs_open(SETTINGS_NAMESPACE, NVS_READONLY, &storage) != ESP_OK) return;
    uint8_t version = 0;
    if (nvs_get_u8(storage, "version", &version) != ESP_OK || version != SETTINGS_VERSION) {
        nvs_close(storage); return;
    }
    size_t size = sizeof(onboard_pixel);
    if (nvs_get_blob(storage, "onboard", &onboard_pixel, &size) != ESP_OK || size != sizeof(onboard_pixel) || !pixel_valid(&onboard_pixel))
        memset(&onboard_pixel, 0, sizeof(onboard_pixel));
    for (size_t index = 0; index < EXTERNAL_LED_STRING_COUNT; index++) {
        char length_key[8], pixels_key[8];
        snprintf(length_key, sizeof(length_key), "len%u", (unsigned)(index + 1));
        snprintf(pixels_key, sizeof(pixels_key), "px%u", (unsigned)(index + 1));
        uint32_t length = 0;
        size = sizeof(strings[index].pixels);
        if (nvs_get_u32(storage, length_key, &length) != ESP_OK || length > LED_STRING_MAXIMUM_PHYSICAL_LENGTH ||
            nvs_get_blob(storage, pixels_key, strings[index].pixels, &size) != ESP_OK || size != sizeof(strings[index].pixels)) {
            length = 0; memset(strings[index].pixels, 0, sizeof(strings[index].pixels));
        }
        strings[index].length = length;
    }
    nvs_close(storage);
}

static void refresh_task(void *unused)
{
    (void)unused;
    TickType_t next = xTaskGetTickCount();
    while (true) {
        vTaskDelayUntil(&next, pdMS_TO_TICKS(REFRESH_MILLISECONDS));
        xSemaphoreTake(state_mutex, portMAX_DELAY);
        for (size_t index = 0; index < EXTERNAL_LED_STRING_COUNT; index++) {
            esp_err_t result = transmit_string(&strings[index]);
            if (result != ESP_OK) ESP_LOGE(TAG, "Could not refresh string %u: %s", (unsigned)(index + 1), esp_err_to_name(result));
        }
        transmit_onboard();
        xSemaphoreGive(state_mutex);
    }
}

esp_err_t led_controller_start(void)
{
    state_mutex = xSemaphoreCreateMutex();
    ESP_RETURN_ON_FALSE(state_mutex != NULL, ESP_ERR_NO_MEM, TAG, "Could not create state mutex");
    load_settings();
    ESP_RETURN_ON_ERROR(initialize_onboard(), TAG, "Could not initialize onboard LED");
    ESP_RETURN_ON_ERROR(transmit_onboard(), TAG, "Could not apply onboard state");
    for (size_t index = 0; index < EXTERNAL_LED_STRING_COUNT; index++) {
        ESP_RETURN_ON_ERROR(initialize_string(&strings[index]), TAG, "Could not initialize string");
        ESP_RETURN_ON_ERROR(transmit_string(&strings[index]), TAG, "Could not apply string state");
    }
    ESP_RETURN_ON_FALSE(xTaskCreate(refresh_task, "refresh-led-outputs", 3072, NULL, 4, NULL) == pdPASS,
                        ESP_ERR_NO_MEM, TAG, "Could not create refresh task");
    return ESP_OK;
}

esp_err_t led_controller_preview_pixel(size_t string_number, size_t led_number, const led_pixel_settings_t *settings)
{
    ESP_RETURN_ON_FALSE(string_number <= EXTERNAL_LED_STRING_COUNT && pixel_valid(settings), ESP_ERR_INVALID_ARG, TAG, "Invalid pixel settings");
    xSemaphoreTake(state_mutex, portMAX_DELAY);
    esp_err_t result;
    if (string_number == 0) {
        if (led_number != 0) result = ESP_ERR_INVALID_ARG;
        else { onboard_pixel = *settings; result = transmit_onboard(); }
    } else if (led_number >= LED_STRING_MAXIMUM_PHYSICAL_LENGTH) result = ESP_ERR_INVALID_ARG;
    else {
        external_string_t *string = &strings[string_number - 1];
        string->pixels[led_number] = *settings;
        if (string->length <= led_number) string->length = led_number + 1;
        result = transmit_string(string);
    }
    xSemaphoreGive(state_mutex);
    return result;
}

esp_err_t led_controller_set_string(size_t string_number, size_t length, const led_pixel_settings_t *settings)
{
    ESP_RETURN_ON_FALSE(string_number >= 1 && string_number <= EXTERNAL_LED_STRING_COUNT &&
                        length >= 1 && length <= LED_STRING_MAXIMUM_PHYSICAL_LENGTH && pixel_valid(settings),
                        ESP_ERR_INVALID_ARG, TAG, "Invalid string settings");
    xSemaphoreTake(state_mutex, portMAX_DELAY);
    external_string_t *string = &strings[string_number - 1];
    size_t old_length = string->length;
    for (size_t i = 0; i < length; i++) string->pixels[i] = *settings;
    if (old_length > length) memset(&string->pixels[length], 0, (old_length - length) * sizeof(string->pixels[0]));
    string->length = old_length > length ? old_length : length;
    esp_err_t result = transmit_string(string);
    if (result == ESP_OK) string->length = length;
    xSemaphoreGive(state_mutex);
    return result;
}

esp_err_t led_controller_get_pixel(size_t string_number, size_t led_number, led_pixel_settings_t *settings)
{
    ESP_RETURN_ON_FALSE(settings != NULL && string_number <= EXTERNAL_LED_STRING_COUNT, ESP_ERR_INVALID_ARG, TAG, "Invalid pixel request");
    xSemaphoreTake(state_mutex, portMAX_DELAY);
    esp_err_t result = ESP_OK;
    if (string_number == 0) {
        if (led_number != 0) result = ESP_ERR_INVALID_ARG; else *settings = onboard_pixel;
    } else if (led_number >= LED_STRING_MAXIMUM_PHYSICAL_LENGTH) result = ESP_ERR_INVALID_ARG;
    else *settings = strings[string_number - 1].pixels[led_number];
    xSemaphoreGive(state_mutex);
    return result;
}

size_t led_controller_get_string_length(size_t string_number)
{
    if (string_number == 0) return 1;
    if (string_number > EXTERNAL_LED_STRING_COUNT) return 0;
    xSemaphoreTake(state_mutex, portMAX_DELAY);
    size_t length = strings[string_number - 1].length;
    xSemaphoreGive(state_mutex);
    return length;
}

esp_err_t led_controller_save_settings(void)
{
    nvs_handle_t storage;
    ESP_RETURN_ON_ERROR(nvs_open(SETTINGS_NAMESPACE, NVS_READWRITE, &storage), TAG, "Could not open settings storage");
    xSemaphoreTake(state_mutex, portMAX_DELAY);
    esp_err_t result = nvs_set_u8(storage, "version", SETTINGS_VERSION);
    if (result == ESP_OK) result = nvs_set_blob(storage, "onboard", &onboard_pixel, sizeof(onboard_pixel));
    for (size_t index = 0; result == ESP_OK && index < EXTERNAL_LED_STRING_COUNT; index++) {
        char length_key[8], pixels_key[8];
        snprintf(length_key, sizeof(length_key), "len%u", (unsigned)(index + 1));
        snprintf(pixels_key, sizeof(pixels_key), "px%u", (unsigned)(index + 1));
        result = nvs_set_u32(storage, length_key, strings[index].length);
        if (result == ESP_OK) result = nvs_set_blob(storage, pixels_key, strings[index].pixels, sizeof(strings[index].pixels));
    }
    if (result == ESP_OK) result = nvs_commit(storage);
    xSemaphoreGive(state_mutex); nvs_close(storage); return result;
}
