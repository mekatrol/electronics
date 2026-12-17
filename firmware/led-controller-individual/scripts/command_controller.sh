#!/bin/bash
#
# Control the LEDs over HTTP from Bash. Requires curl.
#
# Preview LEDs 0 through 9 on external string 1 at 50% intensity (default):
#   ./scripts/command_controller.sh led_controller.lan 1 0 10 255 0 0 50
# The same preview with an explicit mode:
#   ./scripts/command_controller.sh led_controller.lan 1 0 10 255 0 0 50 --preview
# Preview the range, then save all pixel settings to flash:
#   ./scripts/command_controller.sh led_controller.lan 1 0 10 255 0 0 50 --save
# Save the controller's current pixel settings without changing any pixels:
#   ./scripts/command_controller.sh led_controller.lan --save
# Show usage:
#   ./scripts/command_controller.sh --help
#
# Arguments are host, string, starting LED, count, red, green, blue, intensity.
# String 0 is the onboard LED (start 0, count 1). Strings 1-4 accept LEDs
# 0-2047. RGB channels are 0-255 and intensity is a percentage from 0-100.
# Preview changes take effect immediately in RAM. Saving writes every pixel's
# current settings, including previews made earlier or from the web interface.

usage() {
    cat <<EOF_USAGE
Usage: ${0##*/} <host> <string> <start> <count> <red> <green> <blue> <intensity> [--preview|--save]
       ${0##*/} <host> --save
       ${0##*/} --help

Use led_controller.lan as the host. Preview is the default.
--save writes all current pixel settings to flash.
EOF_USAGE
}

fail() {
    echo "Error: $*" >&2
    exit 1
}

# Accept decimal digits, including leading zeros. Check the significant digit
# count before using Bash arithmetic so oversized inputs cannot overflow.
parse_number() {
    local label=$1 input=$2 minimum=$3 maximum=$4 value
    if [[ ! $input =~ ^0*([0-9]{1,4})$ ]]; then
        fail "$label must be an integer from $minimum to $maximum."
    fi
    value=$((10#${BASH_REMATCH[1]}))
    if (( value < minimum || value > maximum )); then
        fail "$label must be an integer from $minimum to $maximum."
    fi
    echo "$value"
}

# Both preview and save use POST. Stop on network or HTTP errors.
post() {
    curl --silent --show-error --fail --globoff --max-time 30 \
        --output /dev/null --request POST "http://${host}$1"
}

save_pixels() {
    post /api/save || fail "$host: Could not confirm that all pixel settings were saved."
    echo "$host: All pixel settings saved to flash."
}

# A standalone save commits settings already in RAM and needs no pixel arguments.
if [[ $# -eq 1 && ( $1 == --help || $1 == -h ) ]]; then
    usage
    exit 0
fi
host=$1
if [[ $# -eq 2 && $2 == --save && -n $host ]]; then
    save_pixels
    exit 0
fi
if [[ -z $host || ( $# -ne 8 && $# -ne 9 ) ]]; then
    usage >&2
    exit 1
fi
mode=${9:---preview}
case $mode in
    --preview|--save) ;;
    *) fail "Unknown mode '$mode'. Use --preview or --save." ;;
esac

# Validate the entire range and colour before sending any updates.
string=$(parse_number String "$2" 0 4) || exit 1
start=$(parse_number Start "$3" 0 2047) || exit 1
count=$(parse_number Count "$4" 1 2048) || exit 1
red=$(parse_number Red "$5" 0 255) || exit 1
green=$(parse_number Green "$6" 0 255) || exit 1
blue=$(parse_number Blue "$7" 0 255) || exit 1
intensity=$(parse_number Intensity "$8" 0 100) || exit 1
end=$((start + count))
if (( end > 2048 || (string == 0 && (start != 0 || count != 1)) )); then
    fail "Use start 0 and count 1 for string 0, or keep the range within LEDs 0-2047 for strings 1-4."
fi

# The firmware previews one pixel per request. If one fails, earlier previews
# remain in RAM and the script skips the flash save.
for ((led = start; led < end; led++)); do
    post "/api/pixel?string=${string}&led=${led}&red=${red}&green=${green}&blue=${blue}&intensity=${intensity}" \
        || fail "$host: Preview failed for string $string, LED $led. Earlier previews may still be in RAM."
    echo "$host: String $string, LED $led previewed."
done

# Save once after every requested preview succeeds.
if [[ $mode == --save ]]; then
    save_pixels
else
    echo "$host: Previewed $count LED(s) in RAM. Use --save to write pixel settings to flash."
fi
