#!/usr/bin/env bash
# 仅回退这块 ESP32-S3 的应用，保留 bootloader、分区表与 NVS 配对信息。
set -euo pipefail
cd "$(dirname "$0")"
umask 077
port=${1:-/dev/ttyACM0}
python="$HOME/.espressif/python_env/idf5.4_py3.10_env/bin/python"
old=firmware/EMO_MAX3_USB_Web_0x10000.bin
board_check() {
    local usb="/sys/class/tty/${port##*/}/device/.."
    if [[ ! -c "$port" || ! -r "$port" || ! -w "$port" ]]; then
        echo "无法读写 $port，请在连接小车的主机终端运行。" >&2
        exit 1
    fi
    if [[ $(cat "$usb/idVendor") != 303a || $(cat "$usb/idProduct") != 1001 ||
          $(cat "$usb/serial") != E8:F6:0A:DC:55:70 ]]; then
        echo "开发板不匹配，停止。" >&2
        exit 1
    fi
}
echo "ea9a1341e71850182ff3009cd9e5ed5afd332b7178cdb62af3c538f5debd2a34  $old" | sha256sum -c -
"$python" -m esptool --chip esp32s3 image_info "$old" >/dev/null
if [[ "$port" == --check ]]; then exit 0; fi
board_check
mkdir -p backup
save=$(mktemp -d backup/before-gamepad-XXXXXXXX)
echo "当前板上应用备份目录 $save"
tool=("$python" -m esptool --chip esp32s3 --port "$port" --baud 460800)
# 分两次读取，先检查分区表。第一次结束后等待 USB 重新枚举。
read_region() {
    board_check
    "${tool[@]}" read_flash --no-progress "$1" "$2" "$3"
    sleep 2
}
read_region 0x8000 0xc00 "$save/partition.bin"
echo "5295e8c42d6fb5f95e4e8a185932c6191d27cfc5078322475347e40e71af815a  $save/partition.bin" | sha256sum -c -
read_region 0x10000 702080 "$save/app.bin"
echo "1eead5b0da5105dd8751c4d05c70389083d78e5d6ccdd8a8b287d5e72f7e8d1c  $save/app.bin" | sha256sum -c -
board_check
"${tool[@]}" write_flash 0x10000 "$old"
echo "应用回退完成。旧版 LB/RB 调节车速，不控制舵机。"
