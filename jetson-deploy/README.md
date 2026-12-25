# Jetson 采集端

把压缩包解压到普通用户可写的目录。程序在本机直接采集 ZED 2i 和 ESP32，并复用 ROS 2 手机网关。Jetson 不需要 ESP-IDF、micro-ROS Agent 或 Node.js。手机继续运行 Expo Go 时，Metro 可以留在原电脑，也可单独部署到 Jetson。

## 1. 核对平台

```bash
uname -m
cat /etc/nv_tegra_release
cat /etc/os-release
ls /opt/ros
```

本包是 Python 源码，不含 x86 二进制。按目标机的 JetPack/L4T 选择 [Jetson ZED SDK](https://docs.stereolabs.com/docs/development/zed-sdk/linux/work-with-nvidia-jetson) 并安装 [pyzed](https://docs.stereolabs.com/docs/development/python/install)，确保与系统 Python、NumPy 和 CUDA 匹配。若安装器没有安装 Python API，可运行 `python3 /usr/local/zed/get_python_api.py`。先用 ZED 工具验证双目，再关闭工具释放设备。

安装目标 Ubuntu 支持的 ROS 2，含 rclpy、sensor_msgs、std_msgs、rcl_interfaces。当前开发环境使用 Ubuntu 22.04、ROS 2 Humble、Python 3.10 和 ZED SDK 4.2.5，未在实体 Jetson 上测试。不同系统不要照搬版本。普通 ROS 原始图像话题可另装 cv_bridge，ZED 数据集直接使用 pyzed。

## 2. 安装与检查

以下按 Ubuntu 22.04 与已安装 ROS 2 Humble 举例。使用系统 Python 创建可见系统包的独立环境，保留 JetPack 和 ROS 的库。若已有可用的系统 OpenCV 和 NumPy，请保留它们，缺失时再安装对应系统包。

```bash
cd ~/jetson-car
source /opt/ros/humble/setup.bash
sudo apt update
sudo apt install python3-venv python3-pip
/usr/bin/python3 -m venv --system-site-packages .venv
.venv/bin/python -m pip install -r requirements.txt
bash start.sh --check
```

若主机用了不同 ROS 2 版本，请改用对应的 setup.bash。检查中没有视频或串口时确认 USB 接线、设备权限、Jetson 供电。必要时执行 `sudo usermod -aG dialout,video "$USER"` 后重新登录。不要用 sudo 启动网关。

## 3. 实机验收

ZED 2i 接 Jetson 的高速 USB，ESP32 接开发板 USB3。保留当前 A 键版 ESP32 固件。关闭电脑上的旧网关，避免同时占用硬件。保持底盘架空、舵机回正空间充足。先做短时检查。

```bash
cd ~/jetson-car
.venv/bin/python phone/collect_dataset.py --check-car
.venv/bin/python phone/collect_dataset.py --hz 10 --duration 10
bash start.sh
```

前两条命令为独立检查，运行结束再启动网关。不要同时运行独立采集和网关预览。每次采集在 datasets 下生成独立目录，包含左右目从 0000 开始的图片和一份 motion.csv。若需要写入外接 SSD，请在首次采集前把 datasets 设置成指向已挂载、可写目录的符号链接。

## 4. 手机

Expo Go 需要运行 Metro 的电脑或 Jetson。使用兼容 SDK 58 的客户端扫码后，选择自定义网关，输入 Jetson 局域网地址（例如 http://192.168.1.20:8080），使用运行网关的 Jetson 用户密码登录。原网关使用 sudo 验证，保留已有命令管理与电源接口。仅在可信隔离网络运行，不要把 HTTP 及 WebSocket 端口暴露到公网。手机桥使用 9090，Metro 默认 8081。

“监控 → 双目数据集”设置频率、开启预览，点击左目可全屏。按 A 开始，再按 A 停止，手机端也可启停。断网不会自动停止录制。先停止采集、关闭预览，再 Ctrl+C 关闭网关。全屏显示成功保存的平均频率，采集频率受 Jetson 型号、供电、存储和温度影响。建议从 10 Hz 开始。机载时钟同步在同一台 Jetson 上完成，舵机记录的是目标角度。

不含原电脑的自定义 ROS 工程、历史数据、命令历史、地图凭据或刷机环境。原网关的示例启动任务与本次采集无关，不能用于启动 Jetson 上未部署的其他应用。
