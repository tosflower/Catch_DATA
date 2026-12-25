"""通过 USB3 查询手柄状态，兼容原 USB4 诊断口。"""
import argparse
import time
import serial
from serial.tools import list_ports


def diagnostic_port(requested):
    if requested:
        return requested
    ports = list(list_ports.comports())
    # 优先选择原生 USB3，多个 ESP32 时要求明确指定设备。
    native = [p.device for p in ports if (p.vid, p.pid) == (0x303A, 0x1001)]
    if len(native) == 1:
        return native[0]
    if native:
        raise SystemExit(f"检测到多个 ESP32，请指定诊断端口 {native}")
    candidates = [p.device for p in ports if p.vid == 0x1A86 and
                  ("CH343" in p.description.upper() or p.pid in (0x55D3, 0x55D4))]
    if len(candidates) == 1:
        return candidates[0]
    for p in ports:
        print(p.device, p.description, p.hwid)
    raise SystemExit("未找到唯一的诊断串口，请检查 USB3 连接或指定端口。")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("port", nargs="?", help="例如 /dev/ttyACM0")
    args = parser.parse_args()
    with serial.Serial(port=None, baudrate=115200, timeout=0.5, write_timeout=1) as port:
        port.dtr = False
        port.rts = False
        port.port = diagnostic_port(args.port)
        try:
            port.open()
        except serial.SerialException as exc:
            raise SystemExit(f"无法打开 {port.port}，请检查 USB 连接和串口权限。{exc}") from exc
        print(f"手柄诊断端口 {port.port}，请让摇杆回中，按几次方向键并松开。", flush=True)
        end = time.monotonic() + 25
        received = False
        while time.monotonic() < end:
            try:
                port.write(b"$CAR,PAD?\r\n")
                # USB3 可能夹带 micro-ROS 探测帧，只解析完整的 PAD 行。
                data = port.read_until(b"\r\n", 1024)
            except serial.SerialException as exc:
                raise SystemExit(f"诊断通信失败，请关闭占用串口的程序。{exc}") from exc
            offset = data.find(b"PAD ")
            if offset >= 0 and data.endswith(b"\r\n"):
                print(data[offset:].decode("ascii", "replace").strip(), flush=True)
                received = True
            time.sleep(0.5)
        if not received:
            raise SystemExit("未收到 PAD 应答。USB3 需新版诊断固件，并请先退出 micro-ROS Agent 和网页控制程序。")


if __name__ == "__main__":
    main()
