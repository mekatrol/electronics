#include <math.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "driver/i2c_master.h"
#include "driver/ledc.h"
#include "esp_check.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "mqtt_client.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "sdkconfig.h"
#include "led_controller.h"
#include "wifi_station.h"

static const char *TAG = "fan-led";
static esp_mqtt_client_handle_t mqtt;
static i2c_master_dev_handle_t sensor;
static SemaphoreHandle_t lock;
static float setpoint = 25, kp = 20, ki = 0.2f, band = 1;
static float integral;
static bool connected;
static uint32_t led_count[2] = {CONFIG_FAN_CONTROLLER_LED_COUNT, CONFIG_FAN_CONTROLLER_LED_COUNT};
static bool led_override[2], fan_override[2];
static bool temperature_override;
static float override_temperature;
static led_pixel_settings_t override_color[2];
static float override_pwm[2];

static void publish(const char *suffix, const char *value)
{
    char topic[192];
    snprintf(topic, sizeof(topic), "%s/%s", CONFIG_FAN_CONTROLLER_TOPIC_PREFIX, suffix);
    if (!connected) {
        ESP_LOGI(TAG, "MQTT output (disconnected) %s = %s", topic, value);
        return;
    }
    int msg_id = esp_mqtt_client_publish(mqtt, topic, value, 0, 0, 1);
    ESP_LOGI(TAG, "MQTT output %s = %s (message id %d)", topic, value, msg_id);
}
static void save_parameters(void)
{
    nvs_handle_t n;
    if (nvs_open("fan-control", NVS_READWRITE, &n) == ESP_OK) {
        float values[] = {setpoint, kp, ki, band};
        nvs_set_blob(n, "params", values, sizeof(values));
        nvs_commit(n); nvs_close(n);
    }
}
static void mqtt_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    esp_mqtt_event_handle_t e = data;
    if (id == MQTT_EVENT_CONNECTED) {
        connected = true;
        ESP_LOGI(TAG, "MQTT connected");
        char topic[192];
        snprintf(topic, sizeof(topic), "%s/set/+", CONFIG_FAN_CONTROLLER_TOPIC_PREFIX);
        esp_mqtt_client_subscribe(mqtt, topic, 1);
    } else if (id == MQTT_EVENT_DISCONNECTED) {
        connected = false;
        ESP_LOGW(TAG, "MQTT disconnected");
    }
    else if (id == MQTT_EVENT_DATA && e->current_data_offset == 0 && e->data_len == e->total_data_len && e->data_len > 0 && e->data_len < 32 && e->topic_len > 0 && e->topic_len < 192) {
        char topic[192], value[32], *end;
        memcpy(topic, e->topic, e->topic_len); topic[e->topic_len] = 0;
        memcpy(value, e->data, e->data_len); value[e->data_len] = 0;
        ESP_LOGI(TAG, "MQTT input %s = %s", topic, value);
        char prefix[192]; snprintf(prefix, sizeof(prefix), "%s/set/", CONFIG_FAN_CONTROLLER_TOPIC_PREFIX);
        if (strncmp(topic, prefix, strlen(prefix))) return;
        const char *key = topic + strlen(prefix);
        xSemaphoreTake(lock, portMAX_DELAY);
        bool valid = false;
        if (!strcmp(key, "temperature_override")) {
            if (!strcmp(value, "release")) { temperature_override = false; valid = true; }
            else {
                float v = strtof(value, &end);
                if (end != value && !*end && isfinite(v) && v >= -40 && v <= 125) {
                    override_temperature = v; temperature_override = true; valid = true;
                }
            }
        }
        for (int index = 0; index < 2; index++) {
            char name[32];
            snprintf(name, sizeof(name), "led%d_override", index + 1);
            if (!strcmp(key, name)) {
                if (!strcmp(value, "release")) { led_override[index] = false; valid = true; }
                else if (strlen(value) == 7 && value[0] == '#') {
                    bool hex = true;
                    for (int j = 1; j < 7; j++) if (!isxdigit((unsigned char)value[j])) hex = false;
                    if (hex) {
                        unsigned long rgb = strtoul(value + 1, NULL, 16);
                        override_color[index] = (led_pixel_settings_t){.red = rgb >> 16, .green = rgb >> 8, .blue = rgb, .intensity_percent = 100};
                        led_override[index] = true; valid = true;
                    }
                }
            }
            snprintf(name, sizeof(name), "pwm%d_override", index + 1);
            if (!strcmp(key, name)) {
                if (!strcmp(value, "release")) { fan_override[index] = false; valid = true; }
                else {
                    float v = strtof(value, &end);
                    if (end != value && !*end && isfinite(v) && v >= 0 && v <= 100) {
                        override_pwm[index] = v; fan_override[index] = true; valid = true;
                    }
                }
            }
            snprintf(name, sizeof(name), "led%d_count", index + 1);
            if (!strcmp(key, name)) {
                char *count_end;
                long count = strtol(value, &count_end, 10);
                if (count_end != value && !*count_end && count >= 1 && count <= LED_STRING_MAXIMUM_PHYSICAL_LENGTH) {
                    nvs_handle_t n;
                    esp_err_t err = nvs_open("fan-control", NVS_READWRITE, &n);
                    if (err == ESP_OK) {
                        char nvs_key[16]; snprintf(nvs_key, sizeof(nvs_key), "led%d_len", index + 1);
                        err = nvs_set_u32(n, nvs_key, (uint32_t)count);
                        if (err == ESP_OK) err = nvs_commit(n);
                        nvs_close(n);
                    }
                    if (err == ESP_OK) { led_count[index] = count; valid = true; }
                    else ESP_LOGE(TAG, "Could not save LED count: %s", esp_err_to_name(err));
                }
            }
        }
        float v = strtof(value, &end);
        while (*end == ' ' || *end == '\n' || *end == '\r') end++;
        if (end != value && !*end && isfinite(v)) {
            bool parameter = true;
            if (!strcmp(key, "setpoint") && v >= -40 && v <= 125) setpoint = v;
            else if (!strcmp(key, "kp") && v >= 0 && v <= 1000) kp = v;
            else if (!strcmp(key, "ki") && v >= 0 && v <= 100) ki = v;
            else if (!strcmp(key, "band") && v >= 0.1f && v <= 50) band = v;
            else parameter = false;
            if (parameter) { integral = 0; save_parameters(); valid = true; }
        }
        xSemaphoreGive(lock);
        if (!valid) ESP_LOGW(TAG, "Invalid MQTT command on %s", topic);
    }
}
static esp_err_t start_mqtt(const char *ip)
{
    (void)ip;
    if (!strlen(CONFIG_FAN_CONTROLLER_BROKER_URI)) return ESP_ERR_INVALID_ARG;
    esp_mqtt_client_config_t config = {
        .broker.address.uri = CONFIG_FAN_CONTROLLER_BROKER_URI,
        .credentials.client_id = CONFIG_FAN_CONTROLLER_CLIENT_ID,
        .credentials.username = CONFIG_FAN_CONTROLLER_USERNAME,
        .credentials.authentication.password = CONFIG_FAN_CONTROLLER_PASSWORD,
    };
    mqtt = esp_mqtt_client_init(&config);
    if (!mqtt) return ESP_FAIL;
    ESP_RETURN_ON_ERROR(esp_mqtt_client_register_event(mqtt, ESP_EVENT_ANY_ID, mqtt_event, NULL), TAG, "MQTT event handler");
    return esp_mqtt_client_start(mqtt);
}
static esp_err_t read_sensor_register(uint8_t reg, uint8_t bytes[2])
{
    esp_err_t err = i2c_master_transmit_receive(sensor, &reg, 1, bytes, 2, 100);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "MCP9808 I2C address 0x18 register 0x%02x read failed: %s (0x%x)",
                 reg, esp_err_to_name(err), (unsigned)err);
        return err;
    }
    ESP_LOGI(TAG, "MCP9808 register 0x%02x = 0x%02x%02x", reg, bytes[0], bytes[1]);
    return ESP_OK;
}
static esp_err_t read_temperature(float *temp)
{
    uint8_t bytes[2];
    esp_err_t err = read_sensor_register(6, bytes);
    if (err != ESP_OK) return err;
    if (bytes[0] != 0 || bytes[1] != 0x54) {
        ESP_LOGW(TAG, "MCP9808 manufacturer ID mismatch: expected 0x0054, got 0x%02x%02x", bytes[0], bytes[1]);
        return ESP_ERR_INVALID_RESPONSE;
    }
    err = read_sensor_register(7, bytes);
    if (err != ESP_OK) return err;
    if (bytes[0] != 0x04) {
        ESP_LOGW(TAG, "MCP9808 device ID mismatch: expected 0x04xx, got 0x%02x%02x", bytes[0], bytes[1]);
        return ESP_ERR_INVALID_RESPONSE;
    }
    err = read_sensor_register(5, bytes);
    if (err != ESP_OK) return err;
    int raw = ((bytes[0] & 0x0f) << 8) | bytes[1];
    if (bytes[0] & 0x10) raw -= 4096;
    *temp = raw / 16.0f;
    if (*temp < -40 || *temp > 125) {
        ESP_LOGW(TAG, "MCP9808 temperature outside supported range: %.2f C", *temp);
        return ESP_ERR_INVALID_RESPONSE;
    }
    ESP_LOGI(TAG, "MCP9808 temperature: %.2f C", *temp);
    return ESP_OK;
}
static void control_task(void *arg)
{
    char value[64];
    while (1) {
        float temp, output, sp, p, i, b;
        bool sensor_valid = read_temperature(&temp) == ESP_OK;
        xSemaphoreTake(lock, portMAX_DELAY);
        bool temp_manual = temperature_override;
        if (temp_manual) temp = override_temperature;
        bool valid = sensor_valid || temp_manual;
        sp = setpoint; p = kp; i = ki; b = band;
        if (valid) {
            float error = temp - sp;
            float candidate = fmaxf(0, fminf(100, integral + i * error));
            float raw = p * error + candidate;
            if ((raw >= 0 && raw <= 100) || (raw > 100 && error < 0) || (raw < 0 && error > 0)) integral = candidate;
            output = fmaxf(0, fminf(100, p * error + integral));
        } else { output = 100; integral = 0; }
        bool led_manual[2], fan_manual[2];
        led_pixel_settings_t colors[2];
        float outputs[2];
        uint32_t counts[2];
        for (int index = 0; index < 2; index++) {
            led_manual[index] = led_override[index]; fan_manual[index] = fan_override[index];
            colors[index] = override_color[index];
            outputs[index] = fan_override[index] ? override_pwm[index] : output;
            counts[index] = led_count[index];
        }
        xSemaphoreGive(lock);
        for (int channel = 0; channel < 2; channel++) {
            uint32_t duty = (uint32_t)lroundf(outputs[channel] * 1023 / 100);
            ledc_set_duty(LEDC_LOW_SPEED_MODE, channel, duty);
            ledc_update_duty(LEDC_LOW_SPEED_MODE, channel);
        }
        led_pixel_settings_t automatic_color = {.intensity_percent = 100};
        if (!valid) { automatic_color.red = 255; automatic_color.blue = 255; }
        else {
            float position = fmaxf(-1.0f, fminf(1.0f, (temp - sp) / b));
            automatic_color.green = (uint8_t)lroundf(255.0f * (1.0f - fabsf(position)));
            if (position < 0) automatic_color.blue = (uint8_t)lroundf(-255.0f * position);
            else automatic_color.red = (uint8_t)lroundf(255.0f * position);
        }
        if (valid) { snprintf(value, sizeof(value), "%.2f", temp); publish("temperature", value); }
        else publish("temperature", "unavailable");
        publish("sensor_status", sensor_valid ? "ok" : "error");
        publish("temperature/override", temp_manual ? "active" : "released");
        for (int index = 0; index < 2; index++) {
            if (!led_manual[index]) colors[index] = automatic_color;
            esp_err_t err = led_controller_set_string(index + 1, counts[index], &colors[index]);
            if (err != ESP_OK) ESP_LOGE(TAG, "LED string update failed: %s", esp_err_to_name(err));
            char topic[32];
            snprintf(topic, sizeof(topic), "led%d/color", index + 1);
            snprintf(value, sizeof(value), "#%02X%02X%02X", colors[index].red, colors[index].green, colors[index].blue);
            publish(topic, value);
            snprintf(topic, sizeof(topic), "led%d/count", index + 1);
            snprintf(value, sizeof(value), "%lu", (unsigned long)counts[index]); publish(topic, value);
            snprintf(topic, sizeof(topic), "led%d/override", index + 1);
            publish(topic, led_manual[index] ? "active" : "released");
            snprintf(topic, sizeof(topic), "pwm%d", index + 1);
            snprintf(value, sizeof(value), "%.1f", outputs[index]); publish(topic, value);
            snprintf(topic, sizeof(topic), "pwm%d/override", index + 1);
            publish(topic, fan_manual[index] ? "active" : "released");
        }
        snprintf(value, sizeof(value), "%.2f", sp); publish("setpoint", value);
        snprintf(value, sizeof(value), "%.2f", p); publish("kp", value);
        snprintf(value, sizeof(value), "%.2f", i); publish("ki", value);
        snprintf(value, sizeof(value), "%.2f", b); publish("band", value);
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}
void app_main(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) { ESP_ERROR_CHECK(nvs_flash_erase()); err = nvs_flash_init(); }
    ESP_ERROR_CHECK(err);
    lock = xSemaphoreCreateMutex(); assert(lock);
    nvs_handle_t n; float values[4]; size_t size = sizeof(values);
    if (nvs_open("fan-control", NVS_READONLY, &n) == ESP_OK) {
        if (nvs_get_blob(n, "params", values, &size) == ESP_OK && size == sizeof(values)) { setpoint = values[0]; kp = values[1]; ki = values[2]; band = values[3]; }
        for (int index = 0; index < 2; index++) {
            char key[16]; uint32_t count;
            snprintf(key, sizeof(key), "led%d_len", index + 1);
            if (nvs_get_u32(n, key, &count) == ESP_OK && count >= 1 && count <= LED_STRING_MAXIMUM_PHYSICAL_LENGTH) led_count[index] = count;
        }
        nvs_close(n);
    }
    ledc_timer_config_t timer = {.speed_mode = LEDC_LOW_SPEED_MODE, .timer_num = LEDC_TIMER_0, .duty_resolution = LEDC_TIMER_10_BIT, .freq_hz = 25000, .clk_cfg = LEDC_AUTO_CLK};
    ESP_ERROR_CHECK(ledc_timer_config(&timer));
    int pins[] = {CONFIG_FAN_CONTROLLER_PWM1_GPIO, CONFIG_FAN_CONTROLLER_PWM2_GPIO};
    for (int c = 0; c < 2; c++) {
        ledc_channel_config_t channel = {.gpio_num = pins[c], .speed_mode = LEDC_LOW_SPEED_MODE, .channel = c, .timer_sel = LEDC_TIMER_0, .duty = 1023};
        ESP_ERROR_CHECK(ledc_channel_config(&channel));
    }
    i2c_master_bus_handle_t bus;
    i2c_master_bus_config_t bus_config = {.i2c_port = I2C_NUM_0, .sda_io_num = CONFIG_FAN_CONTROLLER_SDA_GPIO, .scl_io_num = CONFIG_FAN_CONTROLLER_SCL_GPIO, .clk_source = I2C_CLK_SRC_DEFAULT, .flags.enable_internal_pullup = true};
    ESP_LOGI(TAG, "MCP9808 I2C: port 0, SDA GPIO%d, SCL GPIO%d, address 0x18, 100 kHz",
             CONFIG_FAN_CONTROLLER_SDA_GPIO, CONFIG_FAN_CONTROLLER_SCL_GPIO);
    ESP_ERROR_CHECK(i2c_new_master_bus(&bus_config, &bus));
    i2c_device_config_t dev = {.dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = 0x18, .scl_speed_hz = 100000};
    ESP_ERROR_CHECK(i2c_master_bus_add_device(bus, &dev, &sensor));
    ESP_ERROR_CHECK(led_controller_start());
    assert(xTaskCreate(control_task, "control", 4096, NULL, 5, NULL) == pdPASS);
    err = led_controller_wifi_start(start_mqtt);
    if (err != ESP_OK) ESP_LOGE(TAG, "Wi-Fi start failed: %s", esp_err_to_name(err));
}
