"""检查 Orin 试采的图片编号、尺寸及 CSV 时间关系。"""
import csv
import sys
from pathlib import Path
import cv2

root = Path(sys.argv[1])
camera_only = (root / "frames.csv").exists()
if camera_only and (root / "motion.csv").exists():
    raise SystemExit("同一目录不可混用两种采集模式")
with (root / ("frames.csv" if camera_only else "motion.csv")).open() as stream:
    rows = list(csv.DictReader(stream))
if len(rows) < 2:
    raise SystemExit("试采有效数据不足两对")
last = 0
for i, row in enumerate(rows):
    stamp = int(row["timestamp_ns"])
    if stamp <= last:
        raise SystemExit(f"第 {i} 对时间戳未递增")
    if not camera_only and not (int(row["wheel_before_ns"]) <= stamp <= int(row["wheel_after_ns"])
            and int(row["servo_sample_ns"]) <= stamp):
        raise SystemExit(f"第 {i} 对时间关系异常")
    last = stamp
    for side in ("left", "right"):
        name = f"{side}/{i:04d}.jpg"
        if row[side] != name:
            raise SystemExit(f"CSV 路径错误，预期 {name}")
        image = cv2.imread(str(root / name))
        if image is None or image.shape[:2] != (720, 1280):
            raise SystemExit(f"无法读取 HD720 图像 {name}")
for side in ("left", "right"):
    if len(list((root / side).glob("*.jpg"))) != len(rows):
        raise SystemExit(f"{side} 图片数量与 CSV 不一致")
hz = (len(rows)-1)*1e9/(last-int(rows[0]["timestamp_ns"]))
print(f"图像与 CSV 对应检查通过，共 {len(rows)} 对，实际 {hz:.2f} Hz")
