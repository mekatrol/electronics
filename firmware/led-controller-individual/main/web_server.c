#include "web_server.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "driver/gpio.h"
#include "esp_check.h"
#include "esp_http_server.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "led_controller.h"
#include "sdkconfig.h"

#if CONFIG_LED_CONTROLLER_BOARD_ESP32_S3_ZERO
#define BUTTON_GPIO 7
#elif CONFIG_LED_CONTROLLER_BOARD_ESP32_C6_ZERO
#define BUTTON_GPIO 22
#endif

static volatile bool button_pressed;

static const char INDEX_HTML[] =
    "<!doctype html><meta name=viewport content='width=device-width'><title>Individual LED controller</title>"
    "<style>body{font:18px system-ui,sans-serif;max-width:50rem;margin:2rem auto;padding:0 1rem;background:#f6f7fb;color:#18202b}section{background:white;padding:1.25rem;border:1px solid #ccd2dc;border-radius:.7rem;box-shadow:0 2px 8px #0001}.grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(10rem,1fr));gap:1rem}label{display:flex;flex-direction:column;gap:.35rem}input,button{font:inherit;padding:.55rem}button{cursor:pointer}.actions{display:flex;gap:.7rem;flex-wrap:wrap;margin:1rem 0}.hint{color:#566171;font-size:.9rem}.status{min-height:1.5em}</style>"
    "<h1>Individual LED controller</h1><p>Choose one pixel, set its colour and intensity, then preview it. Save writes every configured pixel to flash.</p>"
    "<section><div class=grid><label>String number<input id=string type=number min=0 max=4 value=0></label><label>LED number<input id=led type=number min=0 max=2047 value=0></label><label>Hex colour<input id=colour type=text value=#000000 maxlength=7 pattern='#[0-9a-fA-F]{6}'></label><label>Intensity: <span id=intensityValue>0%</span><input id=intensity type=range min=0 max=100 value=0></label></div><p class=hint>String 0 is the onboard LED and only accepts LED 0. External strings are 1–4; LEDs are 0–2047.</p></section>"
    "<div class=actions><button onclick=loadPixel()>Load pixel</button><button onclick=preview()>Preview pixel</button><button onclick=save()>Save all pixels</button><button onclick=rebootController()>Restart controller</button></div><p id=status class=status></p>"
    "<script>const q=id=>document.getElementById(id);intensity.oninput=()=>intensityValue.textContent=intensity.value+'%';function target(){return new URLSearchParams({string:string.value,led:led.value})}"
    "async function loadPixel(){let r=await fetch('/api/pixel?'+target());if(!r.ok){status.textContent=await r.text();return}let x=await r.json();colour.value='#'+[x.red,x.green,x.blue].map(v=>v.toString(16).padStart(2,'0')).join('');intensity.value=x.intensity;intensityValue.textContent=x.intensity+'%';status.textContent='Pixel loaded. String length: '+x.stringLength+'.'}"
    "async function preview(){let v=colour.value,p=target();if(!/^#[0-9a-f]{6}$/i.test(v)){status.textContent='Enter a colour in #RRGGBB format.';return}p.set('red',parseInt(v.slice(1,3),16));p.set('green',parseInt(v.slice(3,5),16));p.set('blue',parseInt(v.slice(5),16));p.set('intensity',intensity.value);let r=await fetch('/api/pixel?'+p,{method:'POST'});status.textContent=r.ok?'Preview applied; not saved.':await r.text()}"
    "async function save(){let r=await fetch('/api/save',{method:'POST'});status.textContent=r.ok?'All pixel settings saved to flash.':await r.text()}async function rebootController(){if(!confirm('Restart now? Unsaved previews will be discarded.'))return;let r=await fetch('/api/reboot',{method:'POST'});status.textContent=r.ok?'Restarting controller...':await r.text();if(r.ok)setTimeout(()=>location.reload(),5000)}loadPixel()</script>";

static esp_err_t serve_index(httpd_req_t *request)
{
    httpd_resp_set_type(request, "text/html");
    return httpd_resp_send(request, INDEX_HTML, HTTPD_RESP_USE_STRLEN);
}

static bool query_integer(httpd_req_t *request, const char *name, long *value)
{
    char query[256], text[16], *end;
    if (httpd_req_get_url_query_str(request, query, sizeof(query)) != ESP_OK ||
        httpd_query_key_value(query, name, text, sizeof(text)) != ESP_OK) return false;
    *value = strtol(text, &end, 10);
    return *text != '\0' && *end == '\0';
}

static bool valid_target(long string_number, long led_number)
{
    return string_number >= 0 && string_number <= EXTERNAL_LED_STRING_COUNT &&
           led_number >= 0 && led_number < LED_STRING_MAXIMUM_PHYSICAL_LENGTH &&
           (string_number != 0 || led_number == 0);
}

static esp_err_t get_pixel(httpd_req_t *request)
{
    long string_number, led_number;
    if (!query_integer(request, "string", &string_number) || !query_integer(request, "led", &led_number) ||
        !valid_target(string_number, led_number))
        return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "Use string 0/LED 0 for onboard, or string 1-4/LED 0-2047");
    led_pixel_settings_t pixel;
    ESP_RETURN_ON_ERROR(led_controller_get_pixel(string_number, led_number, &pixel), "web-server", "Could not read pixel");
    char response[160];
    int length = snprintf(response, sizeof(response),
        "{\"string\":%ld,\"led\":%ld,\"red\":%u,\"green\":%u,\"blue\":%u,\"intensity\":%u,\"stringLength\":%u}",
        string_number, led_number, pixel.red, pixel.green, pixel.blue, pixel.intensity_percent,
        (unsigned)led_controller_get_string_length(string_number));
    httpd_resp_set_type(request, "application/json");
    return httpd_resp_send(request, response, length);
}

static esp_err_t preview_pixel(httpd_req_t *request)
{
    long string_number, led_number, red, green, blue, intensity;
    if (!query_integer(request, "string", &string_number) || !query_integer(request, "led", &led_number) ||
        !query_integer(request, "red", &red) || !query_integer(request, "green", &green) ||
        !query_integer(request, "blue", &blue) || !query_integer(request, "intensity", &intensity) ||
        !valid_target(string_number, led_number) || red < 0 || red > 255 || green < 0 || green > 255 ||
        blue < 0 || blue > 255 || intensity < 0 || intensity > 100)
        return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "Invalid string, LED, colour, or intensity");
    const led_pixel_settings_t pixel = {.red = red, .green = green, .blue = blue, .intensity_percent = intensity};
    ESP_RETURN_ON_ERROR(led_controller_preview_pixel(string_number, led_number, &pixel), "web-server", "Could not preview pixel");
    return httpd_resp_sendstr(request, "OK");
}

static esp_err_t save_settings(httpd_req_t *request)
{
    ESP_RETURN_ON_ERROR(led_controller_save_settings(), "web-server", "Could not save settings");
    return httpd_resp_sendstr(request, "OK");
}

static bool read_button(void) { return gpio_get_level(BUTTON_GPIO) == 0; }

static void debounce_button(void *unused)
{
    (void)unused;
    bool candidate = read_button();
    unsigned stable = 0;
    button_pressed = candidate;
    while (true) {
        vTaskDelay(pdMS_TO_TICKS(5));
        bool raw = read_button();
        if (raw != candidate) { candidate = raw; stable = 1; }
        else if (stable < 6) stable++;
        if (stable >= 6) button_pressed = candidate;
    }
}

static esp_err_t initialize_button(void)
{
    const gpio_config_t config = {
        .pin_bit_mask = 1ULL << BUTTON_GPIO, .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE, .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&config), "web-server", "Could not configure button");
    return xTaskCreate(debounce_button, "debounce-button", 2048, NULL, 4, NULL) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}

static esp_err_t get_button(httpd_req_t *request)
{
    char response[32];
    int length = snprintf(response, sizeof(response), "{\"pressed\":%s}", button_pressed ? "true" : "false");
    httpd_resp_set_type(request, "application/json");
    return httpd_resp_send(request, response, length);
}

static void reboot_task(void *unused) { (void)unused; vTaskDelay(pdMS_TO_TICKS(1000)); esp_restart(); }

static esp_err_t reboot_controller(httpd_req_t *request)
{
    if (xTaskCreate(reboot_task, "reboot-controller", 2048, NULL, 5, NULL) != pdPASS)
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR, "Could not schedule restart");
    return httpd_resp_sendstr(request, "Restarting");
}

esp_err_t web_server_start(void)
{
    ESP_RETURN_ON_ERROR(initialize_button(), "web-server", "Could not initialize button");
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.core_id = 0;
    config.max_uri_handlers = 12;
    httpd_handle_t server = NULL;
    ESP_RETURN_ON_ERROR(httpd_start(&server, &config), "web-server", "Could not start HTTP server");
    const httpd_uri_t routes[] = {
        {.uri = "/", .method = HTTP_GET, .handler = serve_index},
        {.uri = "/api/pixel", .method = HTTP_GET, .handler = get_pixel},
        {.uri = "/api/pixel", .method = HTTP_POST, .handler = preview_pixel},
        {.uri = "/api/button", .method = HTTP_GET, .handler = get_button},
        {.uri = "/api/save", .method = HTTP_POST, .handler = save_settings},
        {.uri = "/api/reboot", .method = HTTP_POST, .handler = reboot_controller},
    };
    for (size_t index = 0; index < sizeof(routes) / sizeof(routes[0]); index++)
        ESP_RETURN_ON_ERROR(httpd_register_uri_handler(server, &routes[index]), "web-server", "Could not register route");
    return ESP_OK;
}
