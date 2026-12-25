#!/usr/bin/env bash
set -e
cd -- "$(dirname -- "$0")"
args=()
if [[ -f "${AMAP_ENV:-amap.env}" ]]; then
  args+=(--amap-env "${AMAP_ENV:-amap.env}")
else
  echo "未找到高德配置，仍可输入 WGS-84 坐标进行直线预览。"
fi
if [[ $# -eq 0 ]]; then
  set -- --demo
fi
exec python3 -B jetson.py --camera "${CAMERA:-none}" "${args[@]}" "$@"
