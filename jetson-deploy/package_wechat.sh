#!/usr/bin/env bash
# 仅打包采集依赖和微信页面，排除用户数据与开发者工具私有配置。
set -eu
cd "$(dirname "$0")/.."
tar czf jetson-deploy/wechat-car.tar.gz --transform='s,^WECHAT_README.md$,README.md,;s,^,wechat-car/,' \
  expo-debug/{wechat_gateway,dataset_gateway}.py phone/{collect_dataset,dataset_sync,wheel_velocity,usb_link,control}.py \
  -C jetson-deploy orin.sh verify_orin.py ORIN.md WECHAT_README.md -C .. \
  wechat-ci.cjs wechat-release.sh wechat/{app.js,app.json,project.config.json,README.md} wechat/pages/car.{js,wxml,wxss}
