# 星途小车 · USB 使用说明

## Windows 直接网页控制

本机已安装所需 Python 依赖，COM6 已烧录新版应用。电脑通过 USB 数据线连接小车的 **USB3（OTG）**，无需启动 ROS 2、Agent 或 Wi-Fi。USB4 是 CH343 诊断口，不能替代 USB3。

1. 关闭占用该串口的串口助手、烧录器和其他控制程序。双击 [Start-USB.cmd](Start-USB.cmd)，保留命令窗口。脚本自动识别 ESP32-S3 原生 USB 串口并在默认浏览器打开本机页面。
2. 等待右上角显示“实车在线”。若页面没有自动打开，复制终端中含 # 及连接码的完整链接。仅允许本机访问，端口为 8765，一次只接入一个页面。
3. 选择“手动遥控”，鼠标按住并拖动摇杆可前后或横移，按住左右转按钮转向，松开请求停车。差速模式忽略横移。先架空核对四轮反馈，尤其是之前异常的 M4。当前反馈故障自动锁车配置仍关闭，请预备独立断电措施。
4. 指南针有效时，可选择“定向行走”，设置航向、速度和总时间，点击开始。原地对准时间计入倒计时，失去有效航向时终止。没有避障功能。窗口失焦、切换页面或按红色停车键会终止当前网页指令。请勿同时使用蓝牙手柄，手柄可抢占控制。
5. 使用完毕先停车，再在命令窗口按 Ctrl+C 释放串口。拔线后如程序已退出，重新接线并双击启动。不要在连接实车时运行其他会发送速度的测试脚本。

### 无运动检测

在项目根目录运行以下命令。第一条仅发送零速并检查约 4 秒，第二条用于手动指定串口启动网页。两条分别执行。

```powershell
.\Start-USB.cmd --check
.\Start-USB.cmd COM6
```

实测读取了四路 RPM 和 GNSS 数据，指南针报告 `missing`。这表示固件未识别 AK09911C，不代表已确定器件损坏。断电后检查 J1 的 GND、3.3 V、GPIO9/SCL、GPIO8/SDA 以及模块 RSTN 上拉。程序会重试探测 0x0C、0x0D。确认安装方向、校准和转向符号后再进行自动行走。

其他 Windows 电脑需要 Python 3.10 或更高版本和 pip。脚本优先使用用户目录的 miniconda3，其次使用 PATH 中的 python。缺少 aiohttp 或 pyserial 时会安装到工程内的 .test-tools/web-runtime。直接执行的等效命令为 `python phone/server.py --usb --host 127.0.0.1 --port 8765 --open`，需要相应 Python 环境已有依赖。

## Ubuntu 使用 ROS 2

同一固件可切换到 ROS 2 模式。先完全退出 Windows 直连程序，将 USB3 连接 Ubuntu 主机。USB3 由 ESP32-S3 的 USB Serial/JTAG 提供 CDC 串口，主机担任 USB Host。不要同时打开日志监视器。

```bash
source /opt/ros/jazzy/setup.bash
source ~/microros_ws/install/setup.bash
python3 phone/agent.py
```

脚本自动查找一个 303a:1001 串口，多个设备时使用 `python3 phone/agent.py /dev/ttyACM0`。也可直接运行 `ros2 run micro_ros_agent micro_ros_agent serial --dev /dev/ttyACM0 -b 115200`，设备路径按实际情况替换。另开终端加载 ROS 环境并检查 `ros2 topic echo /esp32/heartbeat`。需要手机遥控时按 [手机端说明](phone/README.md) 启动 server.py。Windows 直连模式无需以上步骤。

## 固件与回退

- [usb_transport.c](main/usb_transport.c) 使用 XRCE 串口分帧。[usb_web.c](main/usb_web.c) 在没有 ROS 会话时接受直连握手，独占同一个端口。网页和 ROS 共用原底盘速度仲裁。USB 直连帧有 CRC32、会话号、板端时间戳和速度限制。主机失去应答约 220 ms 后取消动作，板端约 350 ms 未收到有效请求时释放控制。实际刹停仍取决于底盘惯性。
- 在 ESP-IDF 5.4.3 中，主、副控制台设为 None，启用 USB Serial/JTAG 模块和 Car settings → Use native USB Serial/JTAG。当前配置不向 USB3 打印应用日志。UART0 保留原有 GNSS 与诊断功能。
- 若需恢复 Wi-Fi UDP，关闭 CAR_ROS_USB，设置 SSID、密码、Agent IPv4 和端口，按需恢复 USB Serial/JTAG 日志，重新构建烧录后使用 `python3 phone/agent.py --udp 8888`。原 src/start_car_control.sh 是键盘遥控的旧版 Wi-Fi 启动脚本。
- 本次核对整片备份大小、哈希和分区表后，仅写入应用区 0x10000，未擦除 NVS。原始备份存在本机 backup 目录，含设备数据，请勿分享。应用镜像只适用于相同分区布局，不可作为从 0x0 开始的整片镜像。
