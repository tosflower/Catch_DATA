# Jetson Orin 微信采集端

当前使用 USB 3 双目相机，视频格式为左右拼接 4000 × 1200。接入 ESP32-S3 原生 USB 数据口后，可同步保存车辆数据。首次部署、串口权限、试采和数据说明见 [README](README.md)。

```bash
cd ~/Catch_DATA/jetson-deploy/wechat-car
conda activate catch_data
bash orin.sh check
bash orin.sh car
bash orin.sh test
bash orin.sh start
```

逐条执行，上一条成功后再继续。只测试相机时，在 check 后执行 `bash orin.sh camera-test`，微信预览使用 `bash orin.sh camera-start`。纯相机模式只写 frames.csv，不连接车辆。独立试采和网关不能同时运行。
