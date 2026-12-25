# ESP32-S3 四轮小车 · ESP-IDF 5.4.3

**星途车控与 Jetson**　[统一版 APK](Xingtu-unified-1.0.1.apk) · [部署及操作说明](phone/双手机使用说明.md)。支持单机一体、车载传感器和手持指挥三种模式，沿用 USB 直连或 ROS 2 接口。

**Windows 直接控制**　连接 USB3（OTG），双击 [Start-USB.cmd](Start-USB.cmd)。无需 ROS 2。Ubuntu 使用同一固件时可运行 `python3 phone/agent.py`。详见 [USB 使用说明](USB使用说明.md)。

新增 [ROS 2 手机遥控与指南针定时行走](phone/README.md)。在 Ubuntu 主机运行 `python3 phone/server.py --demo` 可先模拟，接入实车前请核对后轮反馈和航向标定。

[项目文档](项目文档.md)涵盖系统架构、控制逻辑、ROS 2 接口和验收记录。接手调试请先读[项目交接文档](项目交接.md)，其中保存了上次烧录版本、M4 保护现场和后轮单轮测试步骤。

根目录使用 ESP-IDF，入口为 main/app_main.c。工作区旧版 PlatformIO 入口不参与构建。打包版只包含本次 ESP-IDF 源码和上位机脚本。

## 接线与参数

[EMO MAX 3 V1.0 原理图](https://www.7gp.cn/wp-content/uploads/2025/08/SCH_EMO_MAX_3-V1.0_USE.pdf) 上的物理 A/B 标号如下。轮位沿用 car-BLE 混控顺序，需在实车核对。

| 位置 | 驱动输出 | 控制 GPIO A/B | 编码器 | 编码器 GPIO A/B |
| --- | --- | --- | --- | --- |
| M1 左前 | CN8 | 3 / 10 | E1 CN2 | 42 / 41 |
| M2 右前 | CN6 | 11 / 12 | E2 CN3 | 40 / 39 |
| M3 左后 | CN9 | 13 / 14 | E3 CN4 | 38 / 48 |
| M4 右后 | CN7 | 21 / 47 | E4 CN5 | 4 / 18 |

当前配置假设同号接线，实车后轮对应关系待验证。Car settings 里的 Legacy car-BLE wiring 默认关闭。打开才会交叉 E3/E4。Motor polarity 默认 0xC 反转 M3、M4，Encoder polarity 默认 0x6 反转 E2、E3，沿用原程序按物理插口的方向补偿。最低位到最高位依次对应 1、2、3、4。原理图无法确定机械安装方向。

JP5 引脚 1 到 4 分别为 PWR_5V、GND、RXD0、TXD0。J1 引脚 1 到 4 分别为 GND、3.3V、SCL、SDA。J4 的 2 脚是 5V。按模块额定供电接线。USB4 是 CH343P 串口，原生 USB D−/D+ 在 H1 的 21/23 脚。**U10 CH343P 的 TXD 与 JP5 RXD0 共线。接 GNSS TX 前，须确认 U10 TXD 已高阻或硬件隔离，关闭串口软件不会让 TXD 自动高阻。** 未隔离时先断开 GNSS TX。烧录或备份也先断开 GNSS 对 UART0 的驱动。

- GNSS TX → RXD0（GPIO44），GNSS RX ← TXD0（GPIO43），共地，UART0 8N1。当前开启编码器周期打印，固定为 115200。将 CONFIG_CAR_ENCODER_PRINT_MS 设为 0 后，3 秒未收到校验正确的 NMEA 时会轮询 9600、38400、57600、115200。若板载 USB 转串口也驱动 RXD0，需隔离冲突。USB3 用于数据和下载。USB 模式下关闭主副日志控制台。
- AK09911C SDA → GPIO8，SCL → GPIO9，3.3 V 及共地，100 kHz，探测 0x0C、0x0D。RSTN 需由模块上拉或外接高电平，原导航工程的 GPIO3 已用于 M1。前向 +X、右向 −Y，轴向见 main/nav/navigation.h。使用水平航向，无倾斜补偿。远离电机、电源线和磁铁，先校准。
- 原机备份中仍有效且通过 CRC 校验的电机参数为 1:50、120 RPM、限速 75%。这些是配置记录，机械参数还需实测。固件启动时不读取旧版配置。原程序的 E3、E4 交叉设置没有沿用，按你确认的同号接线。
- 在 Car settings → Chassis and encoder calibration 调整减速比、额定转速、目标轮速上限、四倍频计数、轮径、轮距和轴距。默认每电机转 48 个计数，轮端 2400 计数/转。轮径 80 mm、轮距 220 mm、轴距 220 mm 暂按示例和估计值。目标上限为 90 RPM，理论直线速度上限约 0.377 m/s。此限制针对目标值，不能保证实际速度无超调。

### 先检查编码器

手转前先按文末“编码器和闭环诊断”步骤架空四轮、停止所有运动指令并确认维护锁 locked=1。用 wheel_status.py 查看累计计数，或在 ROS 模式下查看 /wheel_ticks。记录数值，手转一只轮子向前一整圈再记录，两次相减预计该轮约 +2400，其余轮接近零。若约为 1440 或 4320，先核实编码器四倍频计数和减速比。若符号或轮序异常，先修正方向或接线再做通电运动测试。

## 构建与首次运行

在已激活的 ESP-IDF 5.4.3 环境操作。按板载 8 MB Flash 配置，分区使用 single app large。请在 menuconfig 将主副控制台设为 None，并确认 Car settings 中启用了原生 USB 传输。首次生成配置时读取可选的本机 sdkconfig.local。

```sh
idf.py menuconfig
idf.py build
idf.py -p COM5 flash
```

仅 Wi-Fi 模式需要配置 SSID 和 Agent，USB 模式不依赖 SSID。建议填目标手柄 MAC。COM5 换成原生 USB 端口。烧录前核对分区，保留需要的旧数据。不要分享包含凭据的本地 sdkconfig、固件或旧源码。

第一次通电先架空四轮，备好断电开关，关闭其他速度发布者。核对驱动板、轮序和编码器供电电平。手转各轮向前，用网页查看瞬时 RPM 或查看 /wheel_rpm，确认对应轮为正，再发低速短时指令。逐轮核对方向后再落地。若编码器符号相反，调整相应 Encoder polarity 位。**当前 CONFIG_CAR_FAULT_LOCKOUT 默认关闭，反馈异常时会记录故障，电机仍可能继续输出。** 仅启用该选项并重新构建、烧录后，反馈故障才会锁定四轮输出直到重启。软件保护不能替代硬件急停。

## 控制及反馈

- main/gamepad.c 扫描 BLE HID 0x1812。适配原 car-BLE 的 LX、LY、RX、RY、方向帽、两字节按键报告。左摇杆前推为 +x，左推为 +y，右摇杆左推为 +yaw。中心 127±15。RY 与方向键仅解析。
- main/control.c 按实际摇杆运动抢占。仅连接、回中、单独按调速键不占用运动控制。手柄运动时丢弃 ROS 速度，回中或断开先清零，再由新的 /cmd_vel 接管。任一来源 500 ms 无更新清零。只在摇杆变化时发包的手柄长推也会超时。
- S0（GPIO5）舵机上电至 90°，LB/L1 向左减角，RB/R1 向右增角，范围 0°～180°。点按 1°，按住 250 ms 后约 50°/s。松开、双键同时按下、断连或手柄 500 ms 未上报时保持角度。仅按键变化时上报的手柄需重复按键。PWM 为 50 Hz、500～2500 μs，使用前核对舵机脉宽范围及机械行程。
- LT/RT（L2/R2）分别降档和升档，每按一次切换一档，双键同时按下保持原档。上电默认一档，五档依次为目标上限的 20%、40%、60%、80%、100%，初始直线满杆约 0.075 m/s，组合推杆也受限。Select 切换麦轮和差速模式，差速禁用横移。L3/R3 启用/关闭零输出时双高制动，默认滑行。Y 将舵机回正至 90°，按住期间优先于 LB/RB。启用日志控制台时 Start 打印轮速和累计计数，不自动转动电机。
- main/motor.c 用 LEDC 16 kHz 和 4 组 PCNT 全正交计数。CPU1 独立 20 ms 控制任务。main/drive.c 按 car-BLE 混控和 PID 移植，四轮同比例限速、斜率限制、前馈学习、积分抗饱和、测量微分（默认 Kd=0）。学习值仅本次运行有效。PWM 幅值达到 35% 时，持续 500 ms 无反馈或反向反馈超过 10 RPM 持续 200 ms 会记录故障。是否锁定输出取决于 CONFIG_CAR_FAULT_LOCKOUT。没有移植全油门自动标定和主动驻车回位。
- main/nav/ 复用原导航项目的 NMEA 解析、波特率检测、AK09911C 采样、校准与滤波。由 ROS 发布数据，未启用原导航项目的 BLE NUS 或自主路径控制。

| ROS 2 话题 | 类型 | 行为 |
| --- | --- | --- |
| /cmd_vel | geometry_msgs/msg/Twist | 订阅，建议持续 10 Hz，x/y 为 m/s，yaw 为 rad/s |
| /wheel_ticks | std_msgs/msg/Int32MultiArray | 约 5 Hz，M1 到 M4 上电以来的有符号累计计数 |
| /wheel_rpm | std_msgs/msg/Float32MultiArray | 约 5 Hz，M1 到 M4 实测轮速 |
| /fix | sensor_msgs/msg/NavSatFix | 约 1 Hz，无效时 status=-1，海拔与大地水准面差均有效时才提供椭球高 |
| /compass/heading | std_msgs/msg/Float32 | 约 5 Hz，北为 0°、顺时针增加，异常时 NaN |
| /compass/command | std_msgs/msg/String | 订阅校准和偏角命令 |
| /esp32/heartbeat | std_msgs/msg/Int32 | 每秒递增，重连归零 |

Ubuntu 端加载 ROS 2 Jazzy 及 micro-ROS Agent 后，在不同终端运行。传感器采用 best effort。最后一行会驱动小车，先架空测试，按 Ctrl+C 停止发送。

```sh
python3 phone/agent.py
ros2 topic echo /wheel_ticks --qos-reliability best_effort
ros2 topic echo /wheel_rpm --qos-reliability best_effort
ros2 topic echo /fix --qos-reliability best_effort
ros2 topic echo /compass/heading --qos-reliability best_effort
ros2 topic pub -r 10 /cmd_vel geometry_msgs/msg/Twist "{linear: {x: 0.08}}"
```

校准时停用所有运动指令，发送下列第一条命令，缓慢多轴旋转传感器至少 20 秒，在 120 秒内发送第二条，随后检查航向输出。拟合要求至少 300 个样本、每轴跨度至少 15 µT。还支持 COMPASS:CAL:CANCEL、COMPASS:CAL:RESET、COMPASS:DECL:数值 和 COMPASS:YAW:数值。角度单位为度，校准保存在 NVS。

```sh
ros2 topic pub --once /compass/command std_msgs/msg/String "{data: 'COMPASS:CAL:START'}"
ros2 topic pub --once /compass/command std_msgs/msg/String "{data: 'COMPASS:CAL:SAVE'}"
```

## 依赖和主机测试

components/microros 含原项目 micro_ros_platformio 的 ESP32-S3 库和许可文件。沿用 UDP 自定义传输。原库经 xtensa-esp-elf-objcopy --strip-debug --redefine-sym clock_gettime=car_ros_clock32 转换，main/udp.c 适配旧版时间布局。若换为原生 IDF 5 库，不要重命名该符号。

```sh
cc -Wall -Wextra -Werror -Imain main/control.c test/control_test.c -o control_test -lm
./control_test
cc -Wall -Wextra -Werror -Imain main/control.c main/drive.c main/nav/nmea_parser.c main/nav/compass_math.c test/drive_test.c -o drive_test -lm
./drive_test
```


## 手柄连接诊断

新版固件支持通过原生 USB3 只读查询手柄，无需改接 USB4。先退出 micro-ROS Agent、网页控制和其他串口程序，架空四轮，摇杆回中并按几次方向键。运行以下命令，观察 `reports` 是否增加。脚本连续查询 25 秒，固件只在没有控制会话时响应。

```sh
python3 test/pad_status.py /dev/ttyACM0 | tee build/pad-status.log
```


此版本使用 NimBLE 主动扫描 BLE HID，直接订阅服务 0x1812 下可通知的 0x2A4D 报告。首次从旧版切换需重新生成 sdkconfig，确认 Bluetooth Host 为 NimBLE。只在首次收到回中的摇杆报告后才接收运动指令。若手柄仅在数据变化时发包，连接后先保持回中、按一下方向键并松开。建议在 Car settings 中填写手柄地址，避免连到其他 HID 设备。

断电后拔掉 JP5 上的 GNSS，再接 USB4 使用 CH343，关闭占用串口的监视器。使用安装了 pyserial 的 Python 运行以下只读状态查询。查询前确保没有其他速度指令，小车四轮已架空。

```sh
python test/pad_status.py COM5
```

- scan 且 candidates=0 表示尚未发现匹配的广播，请让手柄进入 BLE 配对模式。
- connect 或 discover 表示已发现设备，正在连接或查找服务。last_error 为最近一次异常或断开码。
- subscribed 表示已成功订阅通知。reports 是收到的通知总数，bytes 为最近一次通知长度。
- ready 表示已收到手柄回中数据。订阅后仍未 ready 时检查报告长度、手柄模式和摇杆中位。
- 诊断请求仅在未锁定 GNSS 且 UART0 为 115200 时应答。自动波特率扫描时首次应答可能延迟约 12 秒。

## 奇果派配套手柄模式

参考[奇果派遥控器操作说明](https://www.7gp.cn/archives/1714)。关机后按住 X 并短按 Home，确认 4 号灯闪烁。常亮后让摇杆回中，按一下方向键再松开。此版本还会匹配 GamePadPlus V3 和 GAMEPADPLUSV3 本地名称（忽略空格和大小写），并继续验证 HID 服务和报告特征。adv 表示收到的 BLE 广播及扫描响应总次数，v3 表示匹配该名称的次数。扫描计数并非设备数量。


当前版本逐一订阅 HID 输入并请求链路加密，回中后锁定报告通道。现场观察到 GamePadPlus V3 的两个订阅通道、10 字节报告和 80 80 80 80 FF 00 00 的回中前缀。sub 为已订阅数，enc 为加密状态，handle 为当前报告句柄，raw 为最近报告前七字节，err 是上一次错误或断线码。方向键只用于测试报文，行驶使用摇杆。

重连版在连接超时后切换控制器地址解析模式，再从新广播重试；direct=1 表示当前使用广播地址直连。首次实测第二次连接成功，两个 HID 通道订阅并加密。若手柄无数据，回中后按一次方向键。Wi-Fi 断线后限制重试频率，避免持续扫描。状态中 reset 表示主控复位原因，up 是主控启动以来的秒数。

## 编码器和闭环诊断

拔掉 JP5 的 GNSS 后使用 CH343。以安装了 pyserial 的 Python 运行以下命令。第一条只读，第二条锁定驱动输出直到重启，并持续读数。

```sh
python test/wheel_status.py COM5
python test/wheel_status.py COM5 --lock --seconds 30
```

仅在确认 locked=1、停止所有指令且架空车轮后进行手转测试。退出脚本不会解锁。测试结束后手离开车轮，确保手柄回中且 ROS 不发指令，再重启小车。ticks 依次为 M1 至 M4 累计计数。target、rpm、pwm 是最后一个非零速度指令的限斜率目标 RPM、实测 RPM、PID 请求占空比，锁定后保持供排查。reverse、stall、fast、io 是本次启动的反向、无反馈、超速、计数读取错误位掩码，1、2、4、8 分别代表 M1、M2、M3、M4。mask 是当前编码器方向配置。

## 双目数据集采集

[ZED 2i 与车体速度、舵机目标同步采集](phone/数据集采集.md)支持自定义频率，输出左右目图像目录和一份 motion.csv。
