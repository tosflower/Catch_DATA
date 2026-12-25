#!/usr/bin/env bash
# 在 Ubuntu 主机终端同时启动原网关（含采集接口）和 Expo Go。
set -eo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
bash "$root/expo-debug/prepare.sh"
export CAR_APP_DIR="$root/build/expo-app"
cd "$CAR_APP_DIR"
export GATEWAY_PORT=${GATEWAY_PORT:-8080}
export PHONE_BRIDGE_PORT=${PHONE_BRIDGE_PORT:-9090}
log="$root/build/dataset-gateway.log"
(
    if [[ -z "$ROS_DISTRO" ]]; then source /opt/ros/humble/setup.bash; fi
    exec /usr/bin/python3 -Bu "$root/expo-debug/dataset_gateway.py"
) >"$log" 2>&1 &
server=$!
cleanup() {
    kill -TERM "$server" 2>/dev/null || true
    wait "$server" || true
}
trap cleanup EXIT
trap 'exit 130' INT TERM
for ((i=0;i<100;i++)); do
    if ! kill -0 "$server" 2>/dev/null; then tail -35 "$log"; exit 1; fi
    if grep -q 'Uvicorn running on' "$log"; then break; fi
    sleep .2
done
if ! grep -q 'Uvicorn running on' "$log"; then tail -35 "$log"; exit 1; fi
echo "采集网关已启动。手机与电脑连接同一 Wi-Fi，扫码后手动填写对应的网关地址。"
for ip in $(hostname -I); do
    if [[ "$ip" == *.* && "$ip" != *:* ]]; then echo "http://$ip:$GATEWAY_PORT"; fi
done
echo "网关日志 $log"
echo "请先在手机上停止采集，再按 Ctrl+C 退出调试。"
export EXPO_NO_TELEMETRY=1
node_modules/.bin/expo start --go --lan --port "${EXPO_PORT:-8081}"
