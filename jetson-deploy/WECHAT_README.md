# TAMI 智能车 · Jetson 微信采集网关

适用环境为 Jetson Orin NX 16GB、JetPack 6、ZED 2i 和 ESP32-S3 麦轮底盘。本文假设 Jetson 已安装 ZED SDK 和 Python API，ESP32 已运行支持虚拟手柄的固件，手机可打开微信体验版。

**日常启动**　完成首次部署后，激活能运行 ZED 的 Python 环境，再执行以下命令。终端需保持运行。

```bash
cd ~/wechat-car
bash orin.sh start
```

手机和 Jetson 连入同一可信 Wi-Fi，打开已有微信体验版，选择 Jetson 并登录。迁移网关无需重新上传小程序或重新生成体验版二维码。Jetson 无需安装 Node.js、微信开发者工具、ROS 2 或 ESP-IDF。

## 1. 接线与解压

- 将 ESP32 的原生 USB 数据口接到 Jetson，使用可传输数据的线。脚本自动查找 USB 标识为 `303a:1001` 的唯一设备。
- 将 ZED 2i 接到 Jetson 的高速 USB 3 接口。退出 ZED Explorer、串口监视器及其他占用设备的程序。
- 实体手柄仍与 ESP32 配对。首次测试时架空底盘，摇杆回中，确保舵机有足够转动空间。

把 `wechat-car.tar.gz` 复制到 Jetson 用户主目录，首次部署时执行以下命令。若已存在同名工程，请先备份本地修改和数据。

```bash
cd ~
tar -xzf wechat-car.tar.gz
cd ~/wechat-car
bash orin.sh check
```

检查输出中的 Python 路径、ZED SDK、OpenCV、NumPy、串口和磁盘空间。`check` 不会打开相机或驱动车辆。看到“网关依赖正常”且设备已列出时，可直接进入第 3 步。

## 2. 仅在缺少依赖时安装

如果找不到 `pyzed`、`cv2` 或 `numpy`，请先激活平时能运行 ZED 的 Python 环境。不要从原电脑复制 x86 虚拟环境。若缺少的是串口或网关依赖，执行以下命令。

```bash
cd ~/wechat-car
bash orin.sh install
bash orin.sh check
```

使用系统 Python 时，脚本在项目内创建可访问系统包的 `.venv`，若创建失败可先安装 `python3-venv`。使用 Conda 或其他已激活的虚拟环境时，依赖安装在当前环境中，下次启动前也需激活。可通过 `ORIN_PYTHON` 指定解释器路径。

自动发现设备需要 Avahi。手动输入 IP 可跳过此步骤。

```bash
sudo apt update
sudo apt install avahi-daemon avahi-utils
sudo systemctl enable --now avahi-daemon
```

## 3. 选择存储位置并试采

默认存储位置为 `~/wechat-car/datasets/`。如果使用外接 SSD，请在首次试采前确认磁盘已挂载且可写。以下示例仅在挂载点确实为 `/mnt/ssd` 时适用。已有 datasets 目录时保留原目录，先备份再安排迁移。

```bash
cd ~/wechat-car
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

1. 执行 `bash orin.sh start`。首次启动设置 8 至 128 位独立设备密码，请勿使用系统密码。
2. 打开微信体验版，选择附近的 Jetson。找不到时，在 Jetson 另一个终端运行 `hostname -I`，在手机输入与手机同网段的 IPv4 地址。端口固定为 8080。
3. 设置采集频率，点击“开启预览”。预览期间修改频率后点击“应用”。顶部 FPS 是预览刷新率，实际 Hz 是数据保存频率。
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

每次通过微信开始采集都会创建独立目录。左右图片从 0000 开始编号，默认每目 1280 × 720。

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
| 相机打开失败 | 单独用 ZED 工具验证相机，确认 USB 3 连接，退出工具再试 |
| 手机无法连接 | 检查微信本地网络权限、同网段、Wi-Fi 客户端隔离和 TCP 8080 端口 |
| 虚拟手柄无法接管 | 确认底盘静止、无其他手机控制，ESP32 已支持 XTP1 虚拟手柄协议 |
| 忘记设备密码 | 停止网关，使用运行网关的 Python 执行 `python3 -Bu expo-debug/wechat_gateway.py --reset-password`。使用项目虚拟环境时把 python3 换成 .venv/bin/python。重置会撤销所有旧登录 |

网关使用明文 HTTP 和 WebSocket，只在可信的隔离局域网使用，请勿将 8080 端口暴露到公网。登录配置保存在 `~/.config/zed-car/device.json`，不要分享该文件。新登录无固定期限，网关保留最近 8 次登录。

包内 `wechat/` 和微信发布脚本供开发电脑维护使用。仅运行网关时无需执行这些脚本。小程序开发说明见 [微信端 README](wechat/README.md)。
