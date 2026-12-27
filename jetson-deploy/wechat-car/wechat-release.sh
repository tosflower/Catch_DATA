#!/usr/bin/env bash
# 仅上传开发版或生成预览码，不提交审核。
set -eu
cd "$(dirname "$0")"
case "${1:-preview}" in
  preview|upload) ;;
  *) echo "用法 bash wechat-release.sh preview 或 bash wechat-release.sh upload 1.0.0"; exit 1 ;;
esac
umask 077
export WX_APPID=$(node -p "require('./wechat/project.config.json').appid")
dir="$HOME/.config/zed-car"
key="private.$WX_APPID.key"
node wechat-ci.cjs check
mkdir -p "$dir"
if [[ ! -s "$dir/$key" ]]; then
  for folder in "$HOME/下载" "$HOME/Downloads"; do
    if [[ -s "$folder/$key" ]]; then install -m 600 "$folder/$key" "$dir/$key"; break; fi
  done
fi
[[ -s "$dir/$key" ]] || { echo "缺少 $dir/$key"; exit 1; }
if [[ ! -f "$dir/node_modules/miniprogram-ci/package.json" ]]; then
  npm install --prefix "$dir" --no-audit --no-fund miniprogram-ci@2.1.31
fi
node wechat-ci.cjs "${1:-preview}" "${2:-1.0.0}"
