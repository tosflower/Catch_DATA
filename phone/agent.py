"""Run the micro-ROS Agent on the ESP32-S3 native USB port (Ubuntu)."""
import argparse
import os
from pathlib import Path
import shutil


def detect(root=Path("/sys/class/tty")):
    matches = []
    for tty in sorted(root.glob("ttyACM*")):
        for parent in (tty / "device").resolve().parents:
            try:
                vid = (parent / "idVendor").read_text().strip().lower()
                pid = (parent / "idProduct").read_text().strip().lower()
            except OSError:
                continue
            if (vid, pid) == ("303a", "1001"):
                matches.append("/dev/" + tty.name)
            break
    if len(matches) != 1:
        raise ValueError(f"发现 {len(matches)} 个 ESP 原生 USB 串口 {matches}，"
                         "请核对 USB3 接线并显式指定设备，如 python3 agent.py /dev/ttyACM0")
    return matches[0]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("device", nargs="?", help="/dev/ttyACM0 或 /dev/serial/by-id/...，省略时自动检测")
    parser.add_argument("--udp", type=int, metavar="PORT", help="连接旧 Wi-Fi 固件")
    args = parser.parse_args()
    cmd = ["ros2", "run", "micro_ros_agent", "micro_ros_agent"]
    if args.udp is not None:
        if args.device or not 1 <= args.udp <= 65535:
            parser.error("UDP 模式只接受 1–65535 的端口号")
        cmd += ["udp4", "--port", str(args.udp)]
    else:
        try:
            port = args.device or detect()
        except ValueError as exc:
            parser.error(str(exc))
        if not Path(port).is_char_device() or not os.access(port, os.R_OK | os.W_OK):
            parser.error(f"无法读写 {port}，请检查设备、串口权限及 dialout 用户组")
        cmd += ["serial", "--dev", port, "-b", "115200"]
    if not shutil.which("ros2"):
        parser.error("请先加载 ROS 2 和 micro-ROS Agent 工作区")
    print(" ".join(cmd), flush=True)
    os.execvp(cmd[0], cmd)


if __name__ == "__main__":
    main()
