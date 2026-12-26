[English](README.md) | **简体中文**

# MicroTech

MicroTech 是一套基于 ESP-IDF 的触屏固件，适配微雪（Waveshare）的 ESP32-S3 和 ESP32-P4 开发板。从表盘可以查看天气预报、设置倒计时或打开常用应用。开发板和[桌面模拟器](sim/README_ZH.md)运行同一套 LVGL 页面，[产品清单](products/README_ZH.md)决定每个版本使用的板卡、屏幕布局和应用。

[支持的开发板](#支持的开发板) · [构建固件](#构建固件) · [桌面模拟器](#桌面模拟器) · [首次启动](#首次启动) · [源码导览](#源码导览)

## 界面与操作

界面使用简体中文。以下截图由模拟器载入示例数据后生成，点击可查看原图。

**S3** · 表盘、天气与音乐

<p align="center">
  <a href="assets/readme/s3-home.png"><img src="assets/readme/s3-home.png" width="32%" alt="表盘显示秒环、电量和多云天气"></a>
  <a href="assets/readme/s3-weather.png"><img src="assets/readme/s3-weather.png" width="32%" alt="多云天空下显示当前气温、逐小时预报和七天预报"></a>
  <a href="assets/readme/s3-music.png"><img src="assets/readme/s3-music.png" width="32%" alt="播放器显示同步歌词，暂停键两侧是上一首和下一首"></a>
</p>

**表盘快捷操作。** 点时间打开时钟，点日期打开日历，左滑查看最多四个常用应用。点天气摘要查看实况，点「逐小时」查看[气温曲线和每小时降水概率](assets/readme/s3-hourly.png)。天气页的天空背景随当地天气和昼夜变化，使用缓存或数据过期时会显示提示。

**返回与切换应用。** 从屏幕左侧或右侧边缘向内滑动即可返回。默认情况下，单击 HOME 键可从表盘打开应用列表，或从应用回到表盘。双击 HOME 键可查看最近任务。在「系统设置」→「按键设置」中，可以分别设置主页键和电源键的单击、双击和长按动作。

**P4** · 录音、控制中心与音量调节

<p align="center">
  <a href="assets/readme/p4-recorder.png"><img src="assets/readme/p4-recorder.png" width="32%" alt="录音进行到第 4 秒，中央是停止并保存按钮"></a>
  <a href="assets/readme/p4-recorder-card.png"><img src="assets/readme/p4-recorder-card.png" width="32%" alt="控制中心显示录音已进行 7 秒，下方是亮度和音量"></a>
  <a href="assets/readme/p4-volume.png"><img src="assets/readme/p4-volume.png" width="32%" alt="音量为 60%，读数下方是大面积左右滑动区"></a>
</p>

**后台录音。** 挂载 SD 卡并开始录音后，可以切到其他应用。从屏幕顶部中央下拉打开控制中心，「语音备忘录」卡片会显示已录时长。点卡片回到录音页，从右上角的省略号菜单中选择暂停或继续。点中央的方形按钮可停止录音并保存为 WAV 文件。

**调节亮度或音量。** 在控制中心点对应的读数，进入独立调节页。左右短拖可以微调，拖得更远可以快速调节。在滑动区内松手保留改动，移出后松手取消。静音时调节音量不会解除静音。

两款默认固件还提供秒表、倒计时、专注计时、支持九键拼音的备忘录与待办清单、计算器、SD 卡文件浏览器和「飞鸟」小游戏。设置倒计时或输入算式时遇到熄屏，唤醒后可以接着操作。

## 支持的开发板

- [`s3_reference`](products/s3_reference/product.cmake) · Waveshare ESP32-S3-Touch-AMOLED-1.8
- [`p4_reference`](products/p4_reference/product.cmake) · Waveshare ESP32-P4-WIFI6-Touch-LCD-3.5

| 项目 | ESP32-S3 | ESP32-P4 |
| --- | --- | --- |
| 屏幕 | 368×448 AMOLED | 320×480 IPS LCD |
| Wi-Fi / BLE | 原生支持 | 通过 SDIO 连接 ESP32-C6 |
| 音频 | ES8311 | ES8311 |
| SD 卡 | SPI | SDMMC |
| 电源 | 熄屏、CPU 待机 | 仅熄屏 |
| IMU / RTC | 均支持 | 均不支持 |

S3 的[气泡水平仪](assets/readme/s3-level.png)使用板载 IMU。P4 固件不包含该应用及其资源。

**为 P4 构建前请核对芯片版本。** 使用 ESP-IDF 6.1 时，[P4 默认配置](sdkconfig.defaults.esp32p4)生成的固件适用于 **ESP32-P4 1.x**。Wi-Fi 和 BLE 依赖板载 ESP32-C6，其[配套固件](firmware/c6-cp/README_ZH.md)需要单独构建和烧录。若启动时无法建立 ESP-Hosted 链路，P4 仍能离线运行本地应用。

## 构建固件

在已激活 ESP-IDF 6.1 的终端中操作，并准备好 CMake 3.22 或更高版本和 Ninja。[S3](dependencies.lock.esp32s3) 和 [P4](dependencies.lock.esp32p4) 的依赖锁文件都指定了 LVGL 9.6.1。

```sh
git clone --recurse-submodules https://github.com/MingYuan0415/MicroTech.git
cd MicroTech
python -m pip install -r requirements-asset-pipeline.txt
```

如果已有本地仓库，先在根目录执行 `git submodule update --init --recursive`，再执行上面的 Python 依赖安装命令。

下面以 S3 默认产品为例，使用 P4 时将第一行换成 `idf.py set-target esp32p4`。切换目标会替换本地 `sdkconfig`，请先备份需要保留的配置。

```sh
idf.py set-target esp32s3
idf.py build
```

首次构建会准备模拟器所需的托管组件并生成 `build/config/sdkconfig.h`。这一步无需连接开发板。

## 桌面模拟器

完成首次构建后，按[模拟器指南](sim/README_ZH.md#前置条件wsl2--debian--ubuntu)安装宿主机依赖。模拟器使用所选产品的屏幕尺寸。

**生成表盘示例图。** 下面的命令载入 [`current_weather` 示例数据](sim/ci/review/spec.json)，并在终端输出截图目录。无需图形桌面或天气服务账号。

```sh
python3 tools/agent/mt.py ui --pages home/root --state current_weather
```

**操作模拟器。** 在图形桌面的终端中运行以下命令，使用模拟音乐服务。

```sh
SIM_MUSIC_BACKEND=fake python3 sim/dev.py
```

依次输入 `1` 启动、`1` 选择 `home`、`2` 离线运行。用鼠标点击和拖动模拟触摸，**F1** 对应主页键，**F2** 对应电源键。交互窗口不会自动载入上面的示例天气。在终端选择 `0` 退出并停止模拟器。

## 首次启动

连接与构建目标匹配的开发板，在仓库根目录运行以下命令，烧录固件和资源并打开串口监视器。按 `Ctrl+]` 退出监视器。

```sh
idf.py flash monitor
```

在「欢迎使用 MicroTech」页面，选择「在设备上配网」直接输入 Wi-Fi 信息，或选择「手机配网」，用支持 [Device Link](https://github.com/MingYuan0415/mt-device-link-contract/blob/main/README_ZH.md) 的手机客户端通过 BLE 配网。连接成功后点「进入主页」。也可以选择「稍后设置」先离线使用，之后从「系统设置」→「连接向导」重新配网。

### 可选的在线服务

- **实时天气。** 运行 `idf.py menuconfig`，进入 `MicroTech product integration`。将 `Weather server base URL` 设为 `mt-server` 实例的 HTTPS 地址，不含路径、查询参数或片段。将 `Weather device token` 设为该服务签发的设备令牌，不含 `Bearer` 前缀。重新构建并烧录后生效。缺少任一项时，天气页显示「服务未配置」。令牌以明文保存在 `sdkconfig` 中，也会编入固件。
- **QQ 音乐。** 连接 Wi-Fi 后打开「音乐」，选择登录方式并扫码，即可浏览歌单、编辑播放队列和查看同步歌词。

## 源码导览

[架构图](assets/readme/architecture-zh.svg)展示了应用和服务如何连接开发板或模拟器。应用管理器负责导航和页面生命周期。表盘和天气应用从 `weather_service` 读取同一份天气数据。录音由 `recorder_service` 负责，切换应用后仍会继续写入 SD 卡。

构建时，所选字体和图片会打包进 `res` 分区。备忘录保存在独立的 `data` 分区，详见 [16 MB 分区表](partitions_16m_single_app_res_data.csv)。想了解如何裁剪应用，可以参考 S3 的测试产品 [`minimal`](products/minimal/product.cmake)。它只包含表盘、应用列表和设置，关闭了无线功能。

| 想了解的内容 | 阅读入口 |
| --- | --- |
| 启动流程与服务初始化 | [固件入口](main/app_main.c)和[运行时](main/app_runtime.c) |
| 应用选择与资源打包 | [产品清单](products/README_ZH.md)和[内置应用](https://github.com/MingYuan0415/apps/blob/main/README_ZH.md) |
| 页面导航、亮屏恢复和控制中心 | [应用管理器](https://github.com/MingYuan0415/app_manager/blob/main/README_ZH.md)和[服务适配](main/app_runtime_control.c) |
| 音频、网络、存储和传感器 | [中间件](https://github.com/MingYuan0415/middleware/blob/main/README_ZH.md)和[板级支持](https://github.com/MingYuan0415/bsp/blob/main/README_ZH.md) |
| 复现页面与交互 | [模拟器指南](sim/README_ZH.md)、[页面状态](sim/ci/review/spec.json)和[场景用例](sim/ci/scenarios/) |

能安全使用 PSRAM 的缓冲区和任务栈优先放入 PSRAM，为屏幕刷新和音频 DMA 留出连续的内部 SRAM。具体做法见[内存分配原则](doc/code-style.md#9-firmware-memory-placement)和[并发负载下的 DMA 余量检查](doc/verification.md#internal-sram-and-dma-headroom)。

开发和验证流程见[开发指南](AGENTS.md)与[构建及测试指南](doc/verification.md)。模拟器可以验证页面布局和交互，实际无线连接、音频质量、屏幕传输时序和功耗仍需真机验证。

## 许可

MicroTech 是个人兴趣项目，采用 [MIT 许可证](LICENSE)，不提供任何形式的保证、维护承诺或技术支持。
