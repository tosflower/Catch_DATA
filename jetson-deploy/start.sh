#!/usr/bin/env bash
# 以当前普通用户启动，保留原网关的认证方式。
set -eo pipefail
cd "$(dirname "$0")"
export CAR_APP_DIR="$PWD"
if [[ -z "${ROS_DISTRO:-}" ]]; then
    setups=(/opt/ros/*/setup.bash)
    if [[ ${#setups[@]} != 1 || ! -r "${setups[0]}" ]]; then
        echo "请安装并 source 目标 ROS 2 发行版的 setup.bash 后重试。" >&2
        exit 1
    fi
    source "${setups[0]}"
fi
python=/usr/bin/python3
if [[ -x "$PWD/.venv/bin/python" ]]; then python="$PWD/.venv/bin/python"; fi
if [[ "${1:-}" == "--check" ]]; then
    "$python" -B - <<'PY'
import platform,sys,shutil
from pathlib import Path
sys.path[:0]=['expo-debug','gateway']
import dataset_gateway as dg
import gateway, cv2, numpy, serial, pyzed.sl as sl
from serial.tools.list_ports import comports
dg.attach(gateway.app,gateway.require_auth,dg.Dataset(Path('datasets')))
print('系统',platform.machine(),sys.version.split()[0],'OpenCV',cv2.__version__,'NumPy',numpy.__version__,'ZED',sl.Camera.get_sdk_version())
print('ESP32 串口', [p.device for p in comports() if (p.vid,p.pid)==(0x303a,0x1001)] or '未发现')
print('视频设备',[str(p) for p in Path('/dev').glob('video*')] or '未发现')
print('可用空间 %.1f GiB' % (shutil.disk_usage('.').free/1024**3))
print('网关模块检查通过。这里未打开相机或串口。')
PY
    exit
fi
export GATEWAY_PORT=${GATEWAY_PORT:-8080}
export PHONE_BRIDGE_PORT=${PHONE_BRIDGE_PORT:-9090}
echo "手机网关端口 $GATEWAY_PORT，ROS 桥端口 $PHONE_BRIDGE_PORT，数据目录 $PWD/datasets"
hostname -I || true
exec "$python" -Bu expo-debug/dataset_gateway.py
