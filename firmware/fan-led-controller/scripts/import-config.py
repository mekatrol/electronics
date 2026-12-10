import sys
from pathlib import Path

saved, led, mqtt = map(Path, sys.argv[1:])
values = dict(line.split('=', 1) for line in saved.read_text().splitlines() if '=' in line)
for path, mapping in [(led, {'LED_CONTROLLER_WIFI_SSID': 'LED_CONTROLLER_WIFI_SSID', 'LED_CONTROLLER_WIFI_PASSWORD': 'LED_CONTROLLER_WIFI_PASSWORD'}), (mqtt, {'MQTT_SWITCH_WIFI_SSID': 'LED_CONTROLLER_WIFI_SSID', 'MQTT_SWITCH_WIFI_PASSWORD': 'LED_CONTROLLER_WIFI_PASSWORD', 'MQTT_SWITCH_BROKER_URI': 'FAN_CONTROLLER_BROKER_URI', 'MQTT_SWITCH_USERNAME': 'FAN_CONTROLLER_USERNAME', 'MQTT_SWITCH_PASSWORD': 'FAN_CONTROLLER_PASSWORD'})]:
    if not path.exists():
        continue
    for line in path.read_text().splitlines():
        if '=' not in line:
            continue
        key, value = line.split('=', 1)
        target = mapping.get(key.removeprefix('CONFIG_'))
        if target and value != '""' and values.get('CONFIG_' + target, '""') == '""':
            values['CONFIG_' + target] = value
saved.write_text(''.join(f'{k}={v}\n' for k, v in values.items()))
