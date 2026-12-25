[English](README.md) | **简体中文**

# P4 相机调试工具

本工具对照同一帧的 ISP 输出、取景预览、提交给屏幕的像素和可选的 SD 卡成片。
构建与烧录流程见[设备操作说明](../../doc/agent-workflow.md)。屏幕提交数据无法反映面板的实际偏色、撕裂或拖影。

## 配置

调试功能默认关闭。在已配置的 P4 参考产品上，运行 `idf.py menuconfig`，
启用 **MicroTech product integration → P4 camera capture console for lab measurements**。
首次生成 P4 配置时也可叠加[调试默认值](sdkconfig.defaults)。重新构建并烧录。
控制台启动时会预留 3,072,000 字节 PSRAM 存放图像。主机需要 Python 3、Pillow 和 pyserial。
先关闭其他串口监视器。

## 采集

在仓库根目录执行。默认使用 `/dev/ttyACM0`，可用 `--port` 指定其他串口。
在 WSL 中若只有 Windows 能访问热点设备，添加 `--windows` 通过 Windows PowerShell 传输。

```sh
python3 tools/camera_probe/capture.py open stats snap close
python3 tools/camera_probe/capture.py open 'ae 46' 'isp 1120 1130 124 116' trace isp snap close --settle 15
python3 tools/camera_probe/capture.py open uart close
```

第二条命令用于试拍偏绿的明亮主体。`ae` 设置 OV5647 自动曝光目标值（20–100）。
四个 ISP 参数依次是以千分之一为单位的红、蓝增益（700–1500）、对比度（80–160）和饱和度（64–160）。
单独执行 `isp` 可回读参数。参数不写入持久存储，重启恢复固件默认值。
`trace` 每隔五帧从预览图的每个 8×8 区域取一个像素，共记录 24 次。
`stats` 统计约十秒内的提交次数，计算帧率时以实际输出的微秒数为准。

## 数据与所有权

在可信局域网内使用。`snap` 只采集到内存。`shot` 还会按下快门，在 SD 卡上新增一张 PNG。
若传输失败，可在关闭或复位前用 `get1` 重传已完成的样本。部分开发板在打开串口时会复位。
每次调用只允许下载一次。局域网下载时设备临时在无线网卡地址的 TCP 39371 端口接收一次连接。
随机令牌经 USB 串口和 TCP 传递，网络传输未经加密。`uart` 只通过 USB 导出预览图。

相机任务归还帧前复制数据，界面核对帧序号与像素后记录一次连续的完整屏幕提交。
使用 `shot` 时，保存任务会回读已发布的文件。主机检查长度和 CRC，在 `.cache/camera/` 下
或 `--output` 指定的位置新建目录。妥善保管样本，调试后关闭该选项并重新构建、烧录。

## 验证

在仓库根目录执行。以下分析命令默认使用最近的局域网样本，也可自行将 `sample` 设为目标文件路径。

```sh
python3 -m unittest discover -s tools/camera_probe
sample=$(ls -dt .cache/camera/*/sample.cam | head -n 1)
python3 tools/camera_probe/measure.py "$sample"
python3 tools/camera_probe/exposure.py "$(dirname "$sample")/preview.png"
```

单元测试覆盖解码、控制参数和图像统计。分析工具比对 RGB565 采样方式，报告通道饱和比例和亮度分位数。
可用 `--roi X Y WIDTH HEIGHT` 限定测量区域。时序、画质与 SD 卡落盘需真机验证。
