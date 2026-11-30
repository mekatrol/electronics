#!/usr/bin/env bash
set -euo pipefail

# ESP-IDF 6's default Kconfig report can echo string settings, including the
# configured Wi-Fi password, during a build. Keep task output free of secrets.
export KCONFIG_REPORT_VERBOSITY=quiet

if [ "$#" -lt 2 ]; then
  echo "usage: $0 <project-dir> <set-board|clean|build|flash|monitor|flash-monitor> [board-or-serial-port]" >&2
  exit 2
fi

project_dir=$1
action=$2
serial_port=${3:-/dev/ttyACM0}
idf_python=
idf_py=
board_selection_file="$project_dir/.led-controller-board"
target=esp32s3

if [ -f "$board_selection_file" ]; then
  target=$(<"$board_selection_file")
fi

case "$target" in
  esp32s3|esp32c6) ;;
  *)
    echo "invalid board selection in $board_selection_file: $target" >&2
    exit 2
    ;;
esac

build_directory="build-$target"

prepend_path() {
  if [ -d "$1" ]; then
    PATH="$1:$PATH"
  fi
}

configure_versioned_esp_idf() {
  local idf_directory
  local version_directory
  local tools_path
  local candidate

  for idf_directory in "$HOME"/.espressif/v*/esp-idf "$HOME"/esp/esp-idf; do
    if [ ! -f "$idf_directory/tools/idf.py" ]; then
      continue
    fi

    tools_path=${IDF_TOOLS_PATH:-"$HOME/.espressif/tools"}
    version_directory=$(basename "$(dirname "$idf_directory")")
    idf_python="$tools_path/python/$version_directory/venv/bin/python3"

    if [ ! -x "$idf_python" ]; then
      continue
    fi

    export IDF_PATH="$idf_directory"
    export IDF_TOOLS_PATH="$tools_path"
    export IDF_PYTHON_ENV_PATH="$tools_path/python/$version_directory/venv"
    export ESP_IDF_VERSION="${version_directory#v}"

    for candidate in \
      "$tools_path"/xtensa-esp-elf/*/xtensa-esp-elf/bin \
      "$tools_path"/riscv32-esp-elf/*/riscv32-esp-elf/bin \
      "$tools_path"/cmake/*/bin \
      "$tools_path"/ninja/* \
      "$tools_path"/esp-clang/*/esp-clang/bin
    do
      prepend_path "$candidate"
    done

    idf_py="$idf_directory/tools/idf.py"
    export PATH
    return 0
  done

  return 1
}

find_esp_idf() {
  if command -v idf.py >/dev/null 2>&1; then
    return
  fi

  # Prefer the versioned installation layout used by ESP-IDF v6. This avoids
  # export.sh selecting an older, missing Python environment on machines that
  # have had more than one ESP-IDF release installed.
  if configure_versioned_esp_idf; then
    return
  fi

  if [ -n "${ESP_IDF_EXPORT_SH:-}" ] && [ -f "$ESP_IDF_EXPORT_SH" ]; then
    # shellcheck disable=SC1090
    . "$ESP_IDF_EXPORT_SH" >/dev/null
    return
  fi

  if [ -n "${IDF_PATH:-}" ] && [ -f "$IDF_PATH/export.sh" ]; then
    # shellcheck disable=SC1091
    . "$IDF_PATH/export.sh" >/dev/null
    return
  fi

  local export_script
  for export_script in "$HOME"/.espressif/v*/esp-idf/export.sh "$HOME"/esp/esp-idf/export.sh; do
    if [ -f "$export_script" ]; then
      # shellcheck disable=SC1090
      . "$export_script" >/dev/null
      return
    fi
  done

  echo "idf.py was not found." >&2
  echo "Set IDF_PATH, set ESP_IDF_EXPORT_SH, or run from an ESP-IDF terminal." >&2
  exit 127
}

run_idf() {
  find_esp_idf
  if command -v idf.py >/dev/null 2>&1; then
    idf.py -B "$build_directory" "$@" 2>&1 | \
      sed -u '/Default value for LED_CONTROLLER_WIFI_/{N;d;}'
  else
    "$idf_python" "$idf_py" -B "$build_directory" "$@" 2>&1 | \
      sed -u '/Default value for LED_CONTROLLER_WIFI_/{N;d;}'
  fi
}

ensure_build_configured() {
  # A non-IDF or interrupted CMake configure can leave CMakeCache.txt and
  # build.ninja behind without project_description.json. ESP-IDF then trusts
  # that incompatible cache and cannot repair it in place. The directory only
  # contains generated build artifacts, so recreate this narrowly validated
  # target directory from scratch.
  local expected_compiler
  case "$target" in
    esp32s3) expected_compiler=xtensa-esp32s3-elf-gcc ;;
    esp32c6) expected_compiler=riscv32-esp-elf-gcc ;;
  esac

  if [ ! -f "$build_directory/project_description.json" ] ||
     ! grep -q "${expected_compiler}" "$build_directory/project_description.json" 2>/dev/null; then
    case "$build_directory" in
      build-esp32s3|build-esp32c6) ;;
      *) echo "refusing to recreate unexpected build directory: $build_directory" >&2; exit 2 ;;
    esac
    echo "Build metadata is missing; recreating $build_directory for $target."
    rm -rf -- "$build_directory"
    # sdkconfig string values can appear in Kconfig's normal configure output.
    # Keep successful recovery quiet; diagnostics still reach stderr.
    run_idf -D "IDF_TARGET=$target" reconfigure >/dev/null
    update_intellisense_compile_commands "$build_directory"
  fi
}


update_intellisense_compile_commands() {
  local build_dir=$1
  local vscode_dir="$project_dir/.vscode"
  local config_file="$vscode_dir/c_cpp_properties.json"

  mkdir -p "$vscode_dir"

  if [ -f "$config_file" ] && command -v python3 >/dev/null 2>&1; then
    python3 - "$config_file" "$build_dir" <<'PY'
import json
import sys
from pathlib import Path

config_path = Path(sys.argv[1])
build_dir = sys.argv[2]
compile_commands = "${workspaceFolder}/" + build_dir + "/compile_commands.json"

try:
    data = json.loads(config_path.read_text())
except Exception:
    data = {}

data["version"] = 4
configs = data.get("configurations")
if not isinstance(configs, list):
    configs = []

target = None
for config in configs:
    if isinstance(config, dict) and config.get("name") == "ESP-IDF":
        target = config
        break

if target is None:
    target = {"name": "ESP-IDF"}
    configs.append(target)

target["compileCommands"] = compile_commands
target.pop("configurationProvider", None)
target.setdefault("intelliSenseMode", "linux-gcc-x64")

data["configurations"] = configs
config_path.write_text(json.dumps(data, indent=2) + "\n")
PY
  else
    cat > "$config_file" <<EOF
{
  "version": 4,
  "configurations": [
    {
      "name": "ESP-IDF",
      "compileCommands": "\${workspaceFolder}/$build_dir/compile_commands.json",
      "intelliSenseMode": "linux-gcc-x64"
    }
  ]
}
EOF
  fi
}

restore_wifi_configuration() {
  local sdkconfig_file=$1
  local saved_ssid=$2
  local saved_password=$3
  local temporary_file

  if [ -z "$saved_ssid" ] && [ -z "$saved_password" ]; then
    return
  fi

  temporary_file=$(mktemp "${sdkconfig_file}.credentials.XXXXXX")
  while IFS= read -r configuration_line; do
    case "$configuration_line" in
      CONFIG_LED_CONTROLLER_WIFI_SSID=*)
        if [ -n "$saved_ssid" ]; then
          printf '%s\n' "$saved_ssid"
        else
          printf '%s\n' "$configuration_line"
        fi
        ;;
      CONFIG_LED_CONTROLLER_WIFI_PASSWORD=*)
        if [ -n "$saved_password" ]; then
          printf '%s\n' "$saved_password"
        else
          printf '%s\n' "$configuration_line"
        fi
        ;;
      *) printf '%s\n' "$configuration_line" ;;
    esac
  done < "$sdkconfig_file" > "$temporary_file"
  mv "$temporary_file" "$sdkconfig_file"
}

cd "$project_dir"

case "$action" in
  set-board)
    saved_wifi_ssid=
    saved_wifi_password=
    if [ -f sdkconfig ]; then
      saved_wifi_ssid=$(sed -n 's/^\(CONFIG_LED_CONTROLLER_WIFI_SSID=.*\)$/\1/p' sdkconfig)
      saved_wifi_password=$(sed -n 's/^\(CONFIG_LED_CONTROLLER_WIFI_PASSWORD=.*\)$/\1/p' sdkconfig)
    fi
    # sdkconfig is intentionally ignored because it contains credentials, so a
    # source-tree copy cannot carry Wi-Fi settings through Git. When this
    # sibling project is first configured, seed its empty values from the
    # original led-controller sdkconfig without printing either value.
    original_sdkconfig="$project_dir/../led-controller/sdkconfig"
    if { [ -z "$saved_wifi_ssid" ] || [ "$saved_wifi_ssid" = 'CONFIG_LED_CONTROLLER_WIFI_SSID=""' ]; } &&
       [ -f "$original_sdkconfig" ]; then
      original_wifi_ssid=$(sed -n 's/^\(CONFIG_LED_CONTROLLER_WIFI_SSID=.*\)$/\1/p' "$original_sdkconfig")
      if [ -n "$original_wifi_ssid" ] && [ "$original_wifi_ssid" != 'CONFIG_LED_CONTROLLER_WIFI_SSID=""' ]; then
        saved_wifi_ssid=$original_wifi_ssid
        saved_wifi_password=$(sed -n 's/^\(CONFIG_LED_CONTROLLER_WIFI_PASSWORD=.*\)$/\1/p' "$original_sdkconfig")
        echo "Imported Wi-Fi configuration from the original led-controller project."
      fi
    fi
    case "$serial_port" in
      esp32-s3-zero) target=esp32s3 ;;
      esp32-c6-zero) target=esp32c6 ;;
      *)
        echo "unknown board: $serial_port (expected esp32-s3-zero or esp32-c6-zero)" >&2
        exit 2
        ;;
    esac
    build_directory="build-$target"
    run_idf set-target "$target"
    restore_wifi_configuration sdkconfig "$saved_wifi_ssid" "$saved_wifi_password"
    # Kconfig can echo changed string defaults (including Wi-Fi credentials)
    # even with KCONFIG_REPORT_VERBOSITY=quiet, so do not expose this successful
    # reconfigure output in the VS Code task log. Errors still reach stderr.
    run_idf reconfigure >/dev/null
    update_intellisense_compile_commands "$build_directory"
    printf '%s\n' "$target" > "$board_selection_file"
    echo "Selected $serial_port; subsequent tasks will use $build_directory."
    echo "Updated VS Code IntelliSense to use $build_directory/compile_commands.json."
    ;;
  clean)
    run_idf fullclean
    ;;
  build)
    ensure_build_configured
    run_idf build
    ;;
  flash)
    ensure_build_configured
    run_idf -p "$serial_port" flash
    ;;
  monitor)
    ensure_build_configured
    run_idf -p "$serial_port" monitor
    ;;
  flash-monitor)
    ensure_build_configured
    run_idf -p "$serial_port" flash monitor
    ;;
  *)
    echo "unknown action: $action" >&2
    exit 2
    ;;
esac
