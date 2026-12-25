#!/usr/bin/env bash
# 默认复用当前已安装 pyzed 的环境，允许显式指定解释器。
set -eo pipefail
cd "$(dirname "$0")"
py=${ORIN_PYTHON:-python3}
if [[ -z "${ORIN_PYTHON:-}" && -z "${VIRTUAL_ENV:-}" && -z "${CONDA_PREFIX:-}" && -x .venv/bin/python ]]; then
    py=.venv/bin/python
fi
camera_env() {
    "$py" -B - <<'PY'
import sys
print("Python", sys.executable, sys.version.split()[0], flush=True)
import cv2, numpy, pyzed.sl as sl
print("ZED SDK", sl.Camera.get_sdk_version(), "OpenCV", cv2.__version__, "NumPy", numpy.__version__)
PY
}
case "${1:-check}" in
  install)
    camera_env
    # 系统解释器用独立环境，保留 JetPack 和系统安装的相机包。
    if [[ "$("$py" -c 'import sys; print(sys.prefix)')" == /usr ]]; then
        /usr/bin/python3 -m venv --system-site-packages .venv
        py=.venv/bin/python
        camera_env
    fi
    "$py" -m pip install 'pyserial>=3.5' 'fastapi>=0.103.2' 'uvicorn>=0.23.2' 'websockets>=11.0.3'
    ;;
  check)
    uname -m
    if [[ -r /etc/nv_tegra_release ]]; then head -1 /etc/nv_tegra_release; fi
    df -h "$(realpath -e datasets 2>/dev/null || pwd)"
    camera_env
    "$py" -m serial.tools.list_ports -v
    "$py" -B -c "import sys; sys.path.insert(0,'expo-debug'); import wechat_gateway, websockets; print('网关依赖正常')"
    ;;
  car) exec "$py" -Bu phone/collect_dataset.py --check-car ;;
  test)
    # 单独目录确保校验的是本次试采，不会误读历史数据。
    mkdir -p datasets
    dest=$(mktemp -d datasets/test-XXXXXXXX)
    "$py" -Bu phone/collect_dataset.py --hz 10 --duration 10 --output "$dest"
    "$py" -B verify_orin.py "$dest"/*
    ;;
  start) exec "$py" -Bu expo-debug/wechat_gateway.py ;;
  *) echo '用法 bash orin.sh install|check|car|test|start'; exit 2 ;;
esac
