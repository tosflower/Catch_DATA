#!/usr/bin/env bash
# 在 Ubuntu 主机运行，使用独立构建目录，保留原有 Windows 构建产物。
set -eo pipefail
cd "$(dirname "$0")"
port=${1:-/dev/ttyACM0}
check_board() {
    local usb="/sys/class/tty/${port##*/}/device/.."
    if [[ ! -c "$port" ]]; then
        echo "当前环境没有串口设备 $port，请在连接开发板的主机终端运行。" >&2
        exit 1
    fi
    if [[ ! -r "$port" || ! -w "$port" ]]; then
        echo "当前用户没有 $port 的读写权限，请检查 dialout 组权限。" >&2
        exit 1
    fi
    if [[ $(cat "$usb/idVendor") != 303a || $(cat "$usb/idProduct") != 1001 ||
          $(cat "$usb/serial") != 'E8:F6:0A:DC:55:70' ]]; then
        echo "设备与本次连接的 ESP32 不匹配，停止烧录。" >&2
        exit 1
    fi
}
check_board
if ! idf.py --version 2>/dev/null | grep -q 'v5\.4\.3\b'; then
    sdk="$HOME/esp/esp-idf-v5.4.3"
    if [[ ! -f "$sdk/export.sh" ]]; then
        mkdir -p "$HOME/esp"
        git clone --branch v5.4.3 --depth 1 --recursive --shallow-submodules https://github.com/espressif/esp-idf.git "$sdk"
    fi
    # 官方安装器会覆盖残缺文件，先续传并验证下载缓存。
    if [[ $(uname -sm) == "Linux x86_64" ]]; then
        python3 fetch_idf_tools.py "$sdk/tools/tools.json"
    fi
    "$sdk/install.sh" esp32s3
    source "$sdk/export.sh"
fi
idf.py --version | grep 'v5\.4\.3\b'
# 单独复制配置，避免重新生成项目根目录中的 sdkconfig。
out="$PWD/build/servo-linux"
mkdir -p "$out"
cp sdkconfig "$out/sdkconfig"
idf.py -B "$out" -D "SDKCONFIG=$out/sdkconfig" build
grep -q 'main/servo.c' "$out/compile_commands.json"
check_board
idf.py -B "$out" -D "SDKCONFIG=$out/sdkconfig" -p "$port" flash
