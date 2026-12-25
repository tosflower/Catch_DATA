#!/usr/bin/env bash
set -eo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
source_app=${STUDYDY_APP:-"$HOME/studydy/app"}
app="$root/build/expo-app"
# 调试副本与现有工作树隔离，保留原项目未提交的改动和原网关入口。
if [[ ! -f "$app/package.json" ]]; then
    mkdir -p "$app"
    rsync -a --exclude=node_modules --exclude=android --exclude=artifacts --exclude=outputs \
        --exclude='.git*' --exclude=.expo --exclude=.build-cache --exclude=.aws --exclude=.codex \
        --exclude=.agents --exclude=legacy-mobile --exclude=__pycache__ "$source_app/" "$app/"
fi
if [[ ! -x "$app/node_modules/.bin/expo" ]]; then
    cp -a --reflink=auto "$source_app/node_modules" "$app/"
fi
cd "$app/app/(tabs)/monitor"
cp "$root/expo-debug/dataset.tsx" dataset.tsx
python3 - <<'PY'
from pathlib import Path
def insert(file, marker, content):
    path = Path(file)
    text = path.read_text()
    if content not in text:
        if marker not in text:
            raise SystemExit(f"无法定位监控入口 {file}")
        path.write_text(text.replace(marker, content + marker, 1))
insert("index.tsx", '<Row label="终端与 ROS 日志"', '<Row label="双目数据集" value="预览与采集" href="/monitor/dataset" />\n        ')
insert("_layout.tsx", '<Stack.Screen name="terminals"', '<Stack.Screen name="dataset" options={{ title: \'双目数据集\' }} />')
# 全屏时只保留手势，其他图像页面继续显示原有缩放工具栏。
zoom = Path("../../../ui/zoomable-image.tsx")
source = zoom.read_text()
if "hideControls?:" not in source:
    for old, new in [
        ("ZoomableImage({ uri, tag, onFrameLoaded }: {", "ZoomableImage({ uri, tag, onFrameLoaded, hideControls }: {\n  hideControls?: boolean;"),
        ("<View style={{ gap: 8, paddingHorizontal: 20,", "<View style={{ display: hideControls ? 'none' : 'flex', gap: 8, paddingHorizontal: 20,"),
    ]:
        if old not in source:
            raise SystemExit("无法定位图像缩放工具栏")
        source = source.replace(old, new, 1)
    zoom.write_text(source)
PY
