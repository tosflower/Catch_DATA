#!/usr/bin/env bash
# 只启动手机调试服务，采集网关由 Jetson 单独提供。
set -eo pipefail
cd "$(dirname "$0")"
if [[ ! -x node_modules/.bin/expo ]]; then npm ci; fi
export EXPO_NO_TELEMETRY=1
exec node_modules/.bin/expo start --go --lan --port "${EXPO_PORT:-8081}"
