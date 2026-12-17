# Individual LED Controller

ESP-IDF firmware for the Waveshare ESP32-S3-Zero and ESP32-C6-Zero. This is
an independent copy of `led-controller` that controls every addressable pixel
separately through a local web interface.

## Pixel numbering and behaviour

- String `0`, LED `0` is the single onboard addressable LED.
- Strings `1` through `4` are the four external outputs.
- External LED numbers run from `0` through `2047`.
- All external outputs are addressable LED outputs in this project.
- Selecting a high LED number automatically grows that string's transmitted
  length through that pixel. Unconfigured pixels are black.
- Each pixel stores its own RGB hex colour and 0–100 percent intensity.

The web page can load an existing pixel, preview a change immediately, save all
pixel settings to flash, and restart the controller. Preview changes remain in
RAM until **Save all pixels** is clicked. A custom 64 KiB NVS partition provides
enough flash storage for four complete 2,048-pixel configurations.

## Command-line control

Run the scripts from the repository root. The Bash script requires `curl`.
The Windows script supports Windows PowerShell 5.1 and PowerShell 7.

For a pixel range, pass the hostname, string number, starting LED, LED count,
red, green, blue, and intensity in that order. Each RGB channel is 0–255,
and intensity is 0–100 percent. The examples set LEDs 0–9 on external string 1
to red at 50 percent intensity. For the onboard LED, use string 0, start 0,
and count 1.

Preview is the default and applies the changes immediately in RAM. Save writes
**all** current pixel settings to flash, including previews made earlier in
the web interface or either script. When you preview and save in one command,
the script sends the save request only after every requested pixel update succeeds.

### Bash

```bash
# Preview in RAM (add --preview to select this mode explicitly)
./scripts/command_controller.sh led_controller.lan 1 0 10 255 0 0 50

# Preview the range, then save all pixels to flash
./scripts/command_controller.sh led_controller.lan 1 0 10 255 0 0 50 --save

# Save the current settings without changing any pixels
./scripts/command_controller.sh led_controller.lan --save
```

### Windows PowerShell

```powershell
# Preview in RAM (add -Preview to select this mode explicitly)
.\scripts\command_controller.ps1 led_controller.lan 1 0 10 255 0 0 50

# Preview the range, then save all pixels to flash
.\scripts\command_controller.ps1 led_controller.lan 1 0 10 255 0 0 50 -Save

# Save the current settings without changing any pixels
.\scripts\command_controller.ps1 led_controller.lan -SaveOnly
```

## VS Code workflow

Open `firmware/led-controller-individual` as the VS Code folder. The duplicated
tasks provide the same workflow as the original project:

- `Set board`
- `Clean`
- `Build`
- `Flash`
- `Monitor`
- `Flash and Monitor`
- `Clean, Build, and Flash`

Run **Set board** first and select either `esp32-s3-zero` or `esp32-c6-zero`.
Set the Wi-Fi SSID and password under **LED controller** in ESP-IDF menuconfig,
then use **Flash and Monitor**. The serial output reports the DHCP address to
open in a browser.

The task helper preserves Wi-Fi settings when switching boards and maintains
separate `build-esp32s3` and `build-esp32c6` directories. `sdkconfig`, build
directories, and the local board selection are ignored by Git.

## Hardware

The external outputs use GPIO 4, 3, 5, and 6 on the ESP32-S3-Zero and GPIO 3,
2, 4, and 5 on the ESP32-C6-Zero. The onboard WS2812 uses GPIO 21 on the S3 and
GPIO 8 on the C6. External WS2812 pixels use GRB wire order.

Use a 5 V logic buffer such as the SN74AHCT125N between the ESP32 outputs and
the LED strings, connect all grounds, and power the strings from a suitably
rated external 5 V supply. Do not power LED strings from the ESP32 board.
