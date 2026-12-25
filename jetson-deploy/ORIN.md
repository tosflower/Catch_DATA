# Jetson Orin 微信采集端

原电脑执行 bash jetson-deploy/package_wechat.sh 可重新打包。把 wechat-car.tar.gz 复制到 Jetson 用户主目录。以下按 Ubuntu 22.04 举例。保留已支持虚拟手柄的 ESP32 固件，使用原生 USB 数据口，ZED 2i 接高速 USB 3 口。

适用于 Orin NX 16GB、JetPack 6。已装好 ZED SDK 和 Python API 时无需重装。先激活平时运行 ZED 的 Python 环境，关闭占用相机和串口的程序。脚本优先使用 ORIN_PYTHON 指定的解释器，其次是已激活环境、项目 .venv 或 python3。

```bash
cd ~
tar -xzf wechat-car.tar.gz
cd ~/wechat-car
bash orin.sh check
```

如果显示缺少 pyzed，请切回能运行 ZED 的环境。缺少网关依赖时运行 bash orin.sh install，再运行检查。系统 Python 需要 python3-venv，脚本会用 .venv 保留系统包。使用 Conda 或其他虚拟环境时安装到当前环境，以后启动前也要激活该环境。可选安装 avahi-daemon 和 avahi-utils 支持自动发现。若串口权限不足，执行 sudo usermod -aG dialout,video "$USER" 后重新登录。

```bash
bash orin.sh car
bash orin.sh test
bash orin.sh start
```

check 检查环境，不打开相机。car 为独立串口检查，请在麦轮模式下执行。test 为独立试采，结果在 datasets/test-*/ 下，自动核验 JPEG、CSV 和时间戳。若要写入 SSD，首次试采前将 datasets 符号链接指向已挂载且可写的 SSD 目录。不要同时运行独立采集和网关。

首次启动设置独立密码，手机在同一可信 Wi-Fi 下搜索或手动输入 Jetson 的 IPv4，端口 8080。不要暴露公网。开启预览，选择实体或虚拟手柄，用 A 开始和停止采集。先架空车轮验证。网关退出前先停止采集、关闭预览。详见 wechat/README.md。
