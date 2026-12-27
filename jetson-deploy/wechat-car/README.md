# TAMI 智能车 · Jetson 微信采集网关

当前版本使用 OpenCV 和 Linux V4L2 读取 USB 双目相机，无需厂商 SDK。实测平台为 Jetson Orin NX、Ubuntu 24.04、L4T R39.2、Python 3.12。相机为 Global Shutter Camera（USB ID `32e4:e234`），底盘为 ESP32-S3（`303a:1001`）。

## 1. 本机快速启动

```bash
cd ~/Catch_DATA/jetson-deploy/wechat-car
conda activate catch_data
bash orin.sh check
```

`check` 会短暂打开相机、拆分一对图像、释放相机并列出串口。列出端口不代表有读写权限。关闭其他占用相机或串口的程序，以下命令按需单独运行。

| 命令 | 用途 |
|---|---|
| `bash orin.sh camera-test` | 仅相机，10 Hz 试采 10 秒，验证图像和 frames.csv |
| `bash orin.sh camera-start` | 仅相机微信网关，支持预览和录制，禁用车辆控制 |
| `bash orin.sh car` | 只读车辆遥测，不发运动指令 |
| `bash orin.sh test` | 双目和车辆同步试采，验证图像和 motion.csv |
| `bash orin.sh start` | 正常微信网关，要求相机和底盘都可用 |

日常使用运行 `bash orin.sh start` 并保持终端开启。网关不会在串口故障时自动切到纯相机模式。手机与 Jetson 连接同一可信 Wi-Fi。已有微信体验版可沿用原协议，更新小程序界面需重新发布。

## 2. 首次部署

- 相机接高速 USB 3 口。脚本优先使用 `/dev/v4l/by-id/` 下 Global Shutter Camera 的 `video-index0`，否则尝试 `/dev/video0`。若有多台设备，用 `export STEREO_DEVICE=/dev/video0` 指定视频节点。该型号的 `/dev/video1` 不是另一路右目画面。
- ESP32 接原生 USB 数据口，使用支持虚拟手柄的固件。保持实体手柄配对。首次测试架空底盘、摇杆回中，并给舵机留出转动空间。
- 新机器解压项目后进入项目根目录。已有 `catch_data` 环境时跳过创建命令。Jetson 端无需 Node.js、ROS 2 或 ESP-IDF。

```bash
conda create -n catch_data python=3.12 pip -y
conda activate catch_data
bash orin.sh install
bash orin.sh check
```

依赖安装到当前激活环境。使用系统 Python 时需安装 `python3-venv`，脚本在项目内创建 `.venv`。也可用 `ORIN_PYTHON` 指定解释器。

如串口报 Permission denied，可执行 `sudo usermod -aG dialout,video "$USER"` 并注销后重新登录。只想临时授权当前设备时，确认端口后执行 `sudo setfacl -m "u:$USER:rw" /dev/ttyACM0`，重新插拔后需重新授权。

自动发现设备需要 Avahi。手动输入 IP 可跳过此步骤。

```bash
sudo apt update
sudo apt install avahi-daemon avahi-utils
sudo systemctl enable --now avahi-daemon
```

## 3. 选择存储位置并试采

默认存储位置为项目根目录下的 `datasets/`。如果使用外接 SSD，请在首次试采前确认磁盘已挂载且可写。以下示例仅在挂载点确实为 `/mnt/ssd` 时适用。已有 datasets 目录时保留原目录，先备份再安排迁移。

```bash
cd ~/Catch_DATA/jetson-deploy/wechat-car
mountpoint -q /mnt/ssd && mkdir -p /mnt/ssd/tami-datasets && test -w /mnt/ssd/tami-datasets && ln -sT /mnt/ssd/tami-datasets datasets
df -h datasets
```

保持麦轮模式，先单独检查串口，再进行 10 Hz、10 秒的试采。每条命令成功结束后再运行下一条。不要与网关同时运行。

```bash
bash orin.sh car
bash orin.sh test
```

车辆检查会显示四轮 RPM 和舵机目标角度。试采结果位于 `datasets/test-随机编号/时间戳/`。脚本自动核验图片编号、分辨率、数量、CSV 路径及时间戳关系，并给出实际保存频率。理想情况下约 100 对，检查通过并不保证达到目标频率。

## 4. 微信连接与采集

1. 执行 `bash orin.sh start`。只用相机时改用 `bash orin.sh camera-start`，在页面点“开始采集”和“停止采集”，跳过手柄操作。首次启动设置 8 至 128 位独立设备密码，请勿使用系统密码。
2. 打开微信体验版，选择附近的 Jetson。找不到时，在 Jetson 另一个终端运行 `hostname -I`，在手机输入与手机同网段的 IPv4 地址。端口固定为 8080。
3. 设置采集频率，点击“开启预览”。预览期间修改频率后点击“应用”。顶部 FPS 为手机完成绘制的频率，“板端”为 Jetson 生成预览的频率，实际 Hz 是数据保存频率。
4. 点击画面进入左目全屏，选择实体手柄或虚拟手柄。首次低挡验证松手停车和退出控制后停车，再落地使用。
5. 按 A 或点击“开始采集”。确认已存图对数增加。结束时再次按 A 或点击“停止采集”，等待回到预览状态。
6. 关闭预览，再在网关终端按 Ctrl+C。**退出登录、退出全屏或手机断网不会自动停止录制。**

| 操作 | 功能 |
|---|---|
| 左摇杆 / 右摇杆 | 前后与横移 / 旋转 |
| 左右滑动画面或 LB、RB | 左右转动舵机，松手停止 |
| Y | 舵机回到 90° |
| LT / RT | 降挡 / 升挡，共五挡 |
| A | 开始或停止采集 |
| Select | 麦轮与差速切换，停车后操作 |
| L3 / R3 | 保持制动 / 滑行 |
| Start | 查看四轮转速 |

虚拟按键位于右上角“控制”菜单。手机接管时实体手柄输入被忽略。释放控制后，实体手柄先回中再操作。预览停滞时请暂停驾驶。

## 5. 数据文件

相机每帧输出 4000 × 1200，左半帧和右半帧各 2000 × 1200。每目居中裁至 1984 × 1116 后等比缩放。未做双目标定、畸变校正或极线校正。需计算深度时请按实际输出尺寸标定，首次使用可遮挡单侧镜头确认左右顺序。

### 实时预览

微信网关默认以 60 FPS 打开 MJPEG 相机，即使录制目标为 10 Hz，也会尽量以 60 FPS 预览。双目传输尺寸为 768 × 216，左目全屏为 768 × 432。仅当 USB ID 为 `32e4:e234` 且序列号为 `2612140752` 时，预览跳过左侧的黑白码带，按原始帧坐标分别从 x=176 和 x=2096 截取 1888 × 1062 的画面。其他设备或无法识别序列号时，预览沿用原来的等分和 16:9 居中裁剪。录制仍沿用原来的分割方式，每目 1280 × 720，保存的图像中保留码带。录制最高可设 50 Hz，实际速度以页面和 CSV 为准。

- 重启网关即可使用新的板端处理逻辑。微信端的 Canvas 绘制、跳帧和双帧率显示需重新构建小程序，见 [微信端 README](wechat/README.md)。
- 优先使用同一 5 GHz Wi-Fi，观察页面是否显示 WS。HTTP 是 WebSocket 断开时的兼容模式。手机绘制速度还取决于网络、机型和微信版本。预览仅保留最新待绘制帧，画面卡顿或未更新时请停止驾驶。
- 如果 MJPEG 出现花屏，停止网关后用 `STEREO_FPS=30 bash orin.sh start` 或 `STEREO_FPS=30 bash orin.sh camera-start`，以不超过 30 Hz 的目标开启预览，使用 YUYV 30 FPS。独立命令行试采仍按目标频率自动选择 YUYV 30 FPS 或 MJPEG 60 FPS。

### 时间戳和文件

左右目共用 V4L2 帧时间，按主机单调时钟与系统时钟的偏移换算为 Unix 纳秒，跳过过期或时间回退的帧。时间戳精度取决于驱动，未验证传感器曝光时刻和车辆时钟的绝对误差。

纯相机模式只写 `frames.csv`，包含 `timestamp_ns,left,right`。车辆模式写入下列 `motion.csv`。每次通过微信开始采集都会创建独立目录。左右图片从 0000 开始编号，默认每目 1280 × 720。

```text
datasets/20261225_100000_123456/
├── left/0000.jpg
├── right/0000.jpg
└── motion.csv
```

| CSV 字段 | 含义 |
|---|---|
| timestamp_ns | 图像时间戳，Unix 纳秒 |
| left、right | 相对本次采集目录的图片路径 |
| vx_m_s、vy_m_s | 车体前向、左向速度，m/s |
| speed_m_s、wz_rad_s | 平面速率与偏航角速度，m/s 和 rad/s |
| servo_target_deg | 舵机目标角度，单位为度，未测量实际转角 |
| m1_rpm 至 m4_rpm | 四轮编码器转速，转/分钟 |
| wheel_before_ns、wheel_after_ns | 速度插值使用的前后采样时间 |
| servo_sample_ns | 图像时刻之前用于读取舵机目标的采样时间 |
| host_minus_esp_ns、sync_rtt_ns | 主机与 ESP32 的时钟偏移及同步往返时间 |

可手动运行 `python3 verify_orin.py datasets/实际目录名` 检查一段 HD720 JPG 序列。请使用已安装 OpenCV 的解释器。

## 6. 常见问题

| 现象 | 检查方法 |
|---|---|
| 串口找不到 | 运行 `lsusb`、`ls /dev/ttyACM*`，确认使用原生 USB 数据口且仅连接一块目标板 |
| 串口权限不足 | 执行 `sudo usermod -aG dialout,video "$USER"`，注销并重新登录 |
| 串口超时或被占用 | 停止其他网关、独立采集脚本和串口监视器，再执行 `bash orin.sh car` |
| 相机打开失败 | 检查 `lsusb`、`ls -l /dev/v4l/by-id/`、USB 3 连接和设备占用，运行 `bash orin.sh check` |
| 手机无法连接 | 检查微信本地网络权限、同网段、Wi-Fi 客户端隔离和 TCP 8080 端口 |
| 虚拟手柄无法接管 | 确认底盘静止、无其他手机控制，ESP32 已支持 XTP1 虚拟手柄协议 |
| 忘记设备密码 | 停止网关，使用运行网关的 Python 执行 `python3 -Bu expo-debug/wechat_gateway.py --reset-password`。使用项目虚拟环境时把 python3 换成 .venv/bin/python。重置会撤销所有旧登录 |

网关使用明文 HTTP 和 WebSocket，只在可信的隔离局域网使用，请勿将 8080 端口暴露到公网。登录配置保存在 `~/.config/zed-car/device.json`，不要分享该文件。新登录无固定期限，网关保留最近 8 次登录。

包内 `wechat/` 和微信发布脚本供开发电脑维护使用。仅运行网关时无需执行这些脚本。小程序开发说明见 [微信端 README](wechat/README.md)。
