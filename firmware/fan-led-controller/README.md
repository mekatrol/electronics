# Fan LED controller

ESP-IDF firmware for Waveshare ESP32-S3-Zero and ESP32-C6-Zero. OP1 and OP2 drive WS2812B strings, OP3 and OP4 produce the same 25 kHz cooling demand. The MCP9808 at I2C address 0x18 measures temperature in °C. Set its address pins low; provide suitable SDA/SCL pull-ups to 3.3 V. The default MCP9808 pins are SDA GPIO20 and SCL GPIO21 on the ESP32-C6-Zero, and SDA GPIO8 and SCL GPIO9 on the ESP32-S3-Zero. Pin assignments and LED count are in menuconfig under Fan LED controller. Defaults for OP1–OP4 match the individual controller; verify SDA/SCL and all wiring for the actual board.

ESP GPIOs are **3.3 V**, not 5 V: use appropriate level shifting and fan driver hardware. The fan interface must produce 0 V at 0% and 5 V at 100%, with the same polarity for intermediate PWM. Do not connect a fan or 5 V directly to an ESP GPIO. Confirm the fan and driver electrical requirements before use. LED strings likewise need suitable 5 V power and data level shifting. All grounds must be common. PWM defaults to full demand on a sensor read error; verify the external circuit actually makes this run the fans.

Open this directory in VS Code. Run **Set board**, then **Build**, **Flash**, or **Monitor**; **Clean** removes generated build artifacts. The board task preserves Wi-Fi, MQTT and other fan configuration across target changes. On initial board selection it imports locally available Wi-Fi and broker credentials from the sibling LED controller and `/home/dad/repos/home-net/devices/mqtt-switch-c/sdkconfig`. Set or change them with `idf.py menuconfig`. The generated sdkconfig, backups, build products and board selection are ignored by Git; never put credentials in tracked defaults. The client ID and topic prefix should be unique for each device. TLS broker connections require appropriate ESP-MQTT certificate configuration.

## MQTT

The default prefix is `fan-led-controller`; configure it in menuconfig. Publish plain numeric values to these QoS 1 command topics:

| Topic suffix | Meaning | Range / default |
| --- | --- | --- |
| `set/setpoint` | Setpoint in °C | -40 to 125 / 25 |
| `set/kp` | Proportional gain, percent per °C | 0 to 1000 / 20 |
| `set/ki` | Integral gain, percent per °C-second | 0 to 100 / 0.2 |
| `set/band` | Temperature color band half-width in °C | 0.1 to 50 / 1 |

Values are saved in NVS. The PI controller samples once per second, clamps demand to 0–100%, and limits integral windup. Both fans receive the same demand. Tune gains for the actual thermal system. With no overrides active, a sensor error sets fans to 100%, LEDs magenta, `temperature` to `unavailable` and `sensor_status` to `error`; normal status is `ok`.

Retained output topics are `temperature` (°C), `sensor_status`, `led1/color`, `led2/color` (`#RRGGBB`), `pwm1`, `pwm2` (percent), `setpoint`, `kp`, `ki`, and `band`. The LEDs blend from blue at setpoint minus band, through green at the setpoint, to red at setpoint plus band. Temperatures outside the band stay blue or red. For example, with a 25 °C setpoint and a 1 °C band, 24.5 °C produces a blue-green mix and 25.5 °C a yellow mix. Status is refreshed every second when connected; control continues without Wi-Fi or MQTT using the last saved parameters.

### Testing overrides and LED counts

Send commands to the following topic suffixes under the configured prefix. Each output is independent. Changes are applied on the next control cycle (normally within one second).

| Command suffix | Payload | Effect |
| --- | --- | --- |
| `set/temperature_override` | Number from `-40` to `125` | Use this temperature in °C for PI control and automatic LED colors. |
| `set/temperature_override` | `release` | Return to the physical temperature sensor. |
| `set/led1_override`, `set/led2_override` | `#RRGGBB` | Override the string with that color at full intensity. |
| `set/led1_override`, `set/led2_override` | `release` | Return that string to temperature control. |
| `set/pwm1_override`, `set/pwm2_override` | Number from `0` to `100` | Override the fan output percentage. |
| `set/pwm1_override`, `set/pwm2_override` | `release` | Return that fan to temperature control. |
| `set/led1_count`, `set/led2_count` | Integer from `1` to `2048` | Set the number of LEDs in that string. |

For example, publish `35` to `fan-led-controller/set/temperature_override` to test the controller at 35 °C, then publish `release` to the same topic to return to the sensor. You can also publish `#FF0000` to `fan-led-controller/set/led1_override` or `50` to `fan-led-controller/set/pwm1_override`, and then `release` to each topic to restore automatic control. These command payloads are plain text, not JSON. Publish commands without the MQTT retain flag: retained override commands are replayed after a reconnect or restart.

The counts are saved independently in NVS and survive restart; before a count is set, each string uses `CONFIG_FAN_CONTROLLER_LED_COUNT`. Decreasing a count sends black to the removed LEDs before shortening the output. Overrides are temporary in RAM and clear on restart, provided the broker does not replay retained commands. They remain active through an MQTT disconnection. A fan override takes precedence over the sensor-error 100% demand. A temperature override also allows PI control to continue if the sensor fails; release it after testing to restore sensor-error protection. The PI integral continues accumulating across temperature override changes.

The retained status topics `led1/count` and `led2/count` report the configured lengths. `temperature/override`, `led1/override`, `led2/override`, `pwm1/override`, and `pwm2/override` report `active` or `released`. `temperature` reports the temperature used for control, including an override, while `sensor_status` always reports the physical sensor's health. Existing color and PWM status topics report the actual commanded color and duty including overrides.
