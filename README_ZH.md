[English](README.md) | **简体中文**

# MicroTech

MicroTech 是一套基于 ESP-IDF 的触屏固件，适配乐鑫 ESP-Mosaico 和微雪（Waveshare）的 ESP32-S3、ESP32-P4 开发板。你可以在表盘上喂鱼、查看天气预报，也可以用本地照片做壁纸。开发板和[桌面模拟器](sim/README_ZH.md)运行同一套 LVGL 页面，[产品清单](products/README_ZH.md)决定每个版本使用的板卡、屏幕布局和应用。

[支持的开发板](#支持的开发板) · [构建固件](#构建固件) · [桌面模拟器](#桌面模拟器) · [首次启动](#首次启动) · [源码导览](#源码导览)

## 界面与操作

界面使用简体中文。以下截图由模拟器载入示例数据后生成，点击可查看原图。

**S3** · 像素鱼缸、今日概览与照片时钟

<p align="center">
  <a href="assets/readme/s3-aquarium.png"><img src="assets/readme/s3-aquarium.png" width="32%" alt="像素鱼缸里，四条小鱼在时钟下方游动"></a>
  <a href="assets/readme/s3-home.png"><img src="assets/readme/s3-home.png" width="32%" alt="今日概览显示秒环、电量和晴天实况"></a>
  <a href="assets/readme/s3-photo-clock.png"><img src="assets/readme/s3-photo-clock.png" width="32%" alt="照片时钟使用内置灯塔壁纸"></a>
</p>

**切换表盘。** 三款开发板首次使用时都默认显示「像素鱼缸」，轻点水面即可喂鱼。长按表盘任意位置打开「主页风格」，左右滑动预览，点「使用」即可切换。重启后会保留所选风格。在任一表盘上左滑都能查看最多四个常用应用。

- 在**「今日概览」**上，点时间打开时钟，点日期打开日历，点天气摘要查看实况，点「逐小时」查看[气温曲线和每小时降水概率](assets/readme/s3-hourly.png)。天气页支持下拉刷新，天空背景随当地天气和昼夜变化，使用缓存或数据过期时会显示提示。
- **「照片时钟」**默认显示灯塔插画。在预览页点「选图」，可选择直接放在媒体卷根目录下 `DCIM/` 文件夹中的 PNG 或基线 JPEG。图片尺寸须与屏幕一致，Mosaico 为 480×480，S3 为 368×448，P4 为 320×480。原图暂时不可用时显示灯塔，文件恢复后自动换回原壁纸。

**手势与按键。** 从屏幕左侧或右侧边缘向内滑动即可返回。Mosaico 用 AI 键，S3 和 P4 用 HOME 键。默认单击回到表盘，在表盘上单击打开应用网格，双击查看最近任务。长按 Mosaico 的 AI 键或 S3、P4 的 POWER 键打开电源菜单，选择「关机」或「重启」并确认。在「系统设置」→「按键设置」可以调整按键动作。Mosaico 默认单击 BOOT 熄屏或唤醒，熄屏后首次按 AI 只唤醒屏幕。POWER 由硬件控制，开机时按住 BOOT 可进入下载模式。

**P4** · 天气、音乐与控制中心

<p align="center">
  <a href="assets/readme/p4-weather.png"><img src="assets/readme/p4-weather.png" width="32%" alt="晴天下的当前气温、逐小时预报和七天预报入口"></a>
  <a href="assets/readme/p4-music.png"><img src="assets/readme/p4-music.png" width="32%" alt="音乐播放器显示同步歌词和播放控件"></a>
  <a href="assets/readme/p4-recorder-card.png"><img src="assets/readme/p4-recorder-card.png" width="32%" alt="控制中心显示录音已进行 6 秒，蓝牙已连接手机"></a>
</p>

**后台录音。** 挂载媒体卷并开始录音后，可以切到其他应用。从屏幕顶部中央下拉打开控制中心，「语音备忘录」卡片会显示已录时长。点卡片回到[录音页](assets/readme/p4-recorder.png)。点右侧按钮暂停或继续录音，点左侧方块停止录音并保存为 WAV 文件。

**调节亮度或音量。** 在控制中心点对应的读数，进入独立调节页。左右短拖可以[微调](assets/readme/p4-volume.png)，拖得更远可以快速调节。在滑动区内松手保留改动，移出后松手取消。静音时调节音量不会解除静音。

三款默认固件还提供秒表、倒计时、专注计时、支持九键拼音的备忘录与待办清单、计算器、文件浏览器和「飞鸟」小游戏。设置倒计时或输入算式时遇到熄屏，唤醒后可以接着操作。

## 支持的开发板

- [`mosaico_reference`](products/mosaico_reference/product.cmake) · 乐鑫 ESP-Mosaico CoreBoard V1.0 / V1.2（默认）
- [`s3_reference`](products/s3_reference/product.cmake) · Waveshare ESP32-S3-Touch-AMOLED-1.8
- [`p4_reference`](products/p4_reference/product.cmake) · Waveshare ESP32-P4-WIFI6-Touch-LCD-3.5

| 项目 | ESP32-S31 · Mosaico | ESP32-S3 | ESP32-P4 |
| --- | --- | --- | --- |
| 屏幕 | 480×480 AMOLED | 368×448 AMOLED | 320×480 IPS LCD |
| 蓝牙 | Bluedroid · BLE、A2DP Source、AVRCP Target | NimBLE · BLE | NimBLE · BLE |
| Wi-Fi | 内置 | 内置 | 通过 SDIO 连接 ESP32-C6 |
| 音频 | ES8311 | ES8311 | ES8311 |
| 文件存储 | 128 MB SPI NAND | SPI SD 卡 | SDMMC |
| 空闲时的节电方式 | 息屏、蓝牙保连轻睡眠、离线深睡眠 | 息屏、CPU 待机 | 息屏 |
| 摄像头 | 左侧 H2 可选 OV3640 或 SC101IOT | — | 可选 OV5647 |
| IMU / 独立 RTC | 有 / 无 | 有 / 有 | 无 / 无 |
| 指南针 | 两颗 BMM150 磁力计 | — | — |

Mosaico 与 S3 的[气泡水平仪](assets/readme/s3-level.png)使用板载 IMU。两版 Mosaico 主板共用一份固件，启动时识别引脚布局。相机将 PNG 照片存到已挂载卷的 `DCIM/` 目录，Mosaico 内置 NAND 上的照片为 480×480，P4 SD 卡上的照片为 320×480。三款开发板都能在「相册」中浏览此目录。

**Mosaico 待机。** 亮屏期间 CPU 保持最高频率。熄屏达到待机延时后，已认证的蓝牙连接空闲或设备在广播等待重连时，系统可自动进入轻睡眠。空闲的 Wi-Fi 可暂停，直到请求需要 Wi-Fi 或屏幕亮起。手机通过 BLE 传输时，Wi-Fi 可继续暂停。当前 Wi-Fi 凭据尚未保存或 USB 主机总线活跃时，系统会推迟定时待机。串口打开且 DTR 有效时也会阻止手动待机。待机期间插入 USB 线后，唤醒屏幕即可让主机重新识别串口。

启用待机后，蓝牙关闭或手机未绑定时，Mosaico 连续熄屏 30 分钟可进入深睡眠。业务繁忙或备忘录草稿保存失败时，系统会推迟深睡眠。正在运行或暂停的倒计时、专注和秒表也会推迟深睡眠。进入深睡眠失败后，最短重试间隔依次为 30 秒、2 分钟和 10 分钟，亮屏后重置。按 AI 键或使用已开启的抬腕唤醒可从深睡眠重新启动。轻睡眠还可用 BOOT 键唤醒。

在「显示与电源」中可分别设置抬腕亮屏和翻转熄屏，在「声音与触感」中可开关触感反馈并选择强度。倒计时或专注结束时可在熄屏状态下振动提醒。

S3 在蓝牙开启且已绑定手机时保持 CPU 运行以便手机重连。两款设备关闭蓝牙均会保留绑定记录，手机保持连接时也能关机或重启。

**为 P4 构建前请核对芯片版本。** [P4 默认配置](sdkconfig.defaults.esp32p4)生成的固件适用于 **ESP32-P4 1.x**。Wi-Fi 和 BLE 依赖板载 ESP32-C6，其[配套固件](firmware/c6-cp/README_ZH.md)需要单独构建和烧录。若启动时无法建立 ESP-Hosted 链路，P4 仍能离线运行本地应用。

## 构建固件

在已激活 ESP-IDF 6.1.1 的终端中操作，并准备好 CMake 3.22 或更高版本和 Ninja。[S31](dependencies.lock.esp32s31)、[S3](dependencies.lock.esp32s3) 和 [P4](dependencies.lock.esp32p4) 的依赖锁文件都指定了 LVGL 9.6.1。

```sh
git clone --recurse-submodules https://github.com/MingYuan0415/MicroTech.git
cd MicroTech
python -m pip install -r requirements-asset-pipeline.txt
```

如果已有本地仓库，先在根目录执行 `git submodule update --init --recursive`，再执行上面的 Python 依赖安装命令。

新工程默认构建 Mosaico。已有工程可用下面的命令切换到 `esp32s31`。使用微雪开发板时，将目标改成 `esp32s3` 或 `esp32p4`。切换目标会替换本地 `sdkconfig`，请先备份需要保留的配置。

```sh
idf.py set-target esp32s31
python3 tools/agent/mt.py build idf
```

首次构建会准备模拟器所需的托管组件并生成 `build/config/sdkconfig.h`。这一步无需连接开发板。

**并行构建三款默认产品。** 如需用仓库默认配置同时检查三款开发板，可使用[构建工具](doc/agent-workflow.md)。各产品的构建目录位于 `.cache/agent/firmware/<product>/` 下，根目录的 `sdkconfig` 和 `build/` 保持不变。下文的烧录命令使用根目录的构建产物。

```sh
python3 tools/agent/mt.py build idf --products mosaico_reference,s3_reference,p4_reference --jobs 3
```

**主题字体。** 固件与模拟器使用 [MTFont](libs/mtfont/README_ZH.md) 和
[MicroTech Sans SC 字包](layers/app_manager/app_theme/README_ZH.md)。
固件与模拟器只支持 MTF2。随附字包对汉字轮廓做了拟合。设备可以沿用旧版 MTF2 字包。
仅更新字体时，请使用与当前产品和资源布局匹配的 `res` 镜像。
字包占用独立的 `res` 分区空间，与应用镜像分开存放。
递归检出即可获得这两项依赖，常规构建无需转换字体。
工程在板级默认配置之后加载 `sdkconfig.mtfont.defaults`。
如果旧配置仍启用了 `ESP_LVGL_ADAPTER_ENABLE_FREETYPE` 和 `LV_USE_FREETYPE`，
请在 `idf.py menuconfig` 中关闭这两项。从 TTF 或 MTF1 资源迁移时，应用镜像和 `res` 镜像应来自同一次构建，并一起烧录。

## 桌面模拟器

完成首次构建后，按[模拟器指南](sim/README_ZH.md#前置条件wsl2--debian--ubuntu)安装宿主机依赖。模拟器使用所选产品的屏幕尺寸。

**生成表盘示例图。** 下面的命令截取默认的「像素鱼缸」，并在终端输出截图目录。将 `aquarium` 换成 `current_weather` 可查看带示例天气的「今日概览」，换成 `photo_clock` 可查看灯塔壁纸。这些[示例状态](sim/ci/review/spec.json)都无需图形桌面或天气服务账号。

```sh
python3 tools/agent/mt.py ui --pages home/root --state aquarium
```

**操作模拟器。** 在图形桌面的终端中运行以下命令，使用模拟音乐服务。

```sh
SIM_MUSIC_BACKEND=fake python3 sim/dev.py
```

依次输入 `1` 启动、`1` 选择 `home`、`2` 离线运行。用鼠标点击和拖动模拟触摸，Mosaico 用 **F1** 模拟 AI 键、**F2** 模拟 BOOT 键。S3 和 P4 用 **F1** 模拟主页键、**F2** 模拟电源键。交互窗口不会自动载入上面的示例天气。在终端选择 `0` 退出并停止模拟器。

## 首次启动

### ESP-Mosaico

用支持数据传输的 USB 线直连主板 Type-C 口。**运行 MicroTech 时，烧录工具可通过 CDC 自动进入下载模式。** 如果出厂系统的串口无法识别，或应用无法启动，先关机，按住 BOOT，再按 POWER 开机，等 ROM 串口出现后松开 BOOT。可参考乐鑫的 [V1.2 指南](https://docs.espressif.com/projects/esp-dev-kits/zh_CN/latest/esp32s31/esp-mosaico/user_guide.html)和 [V1.0 指南](https://docs.espressif.com/projects/esp-dev-kits/zh_CN/latest/esp32s31/esp-mosaico/user_guide_v1.0.html)。下面的端口名请按实际情况替换。

```sh
python3 tools/agent/mt.py device status --port /dev/ttyACM0 --probe
```

**升级运行 NimBLE 版 MicroTech 的 Mosaico。** 先备份本地 `sdkconfig`，用 S31 默认配置重新生成，恢复各项服务配置后构建。第一次更新需一起烧录分区表、应用和资源。[Mosaico 分区表](partitions_16m_mosaico.csv) 为应用分配 5 MiB、资源分配 9 MiB，沿用原有 NVS 和用户数据分区的地址。

```sh
python3 tools/agent/mt.py device flash --port /dev/ttyACM0 --yes --monitor
```

如果升级前已配对，首次开启蓝牙时设备会清理旧的手机绑定。请在手机的蓝牙设置中取消与 MT 的配对，再重新配对。

**从出厂系统首次安装 MicroTech。** 以下命令会覆盖整块 16 MiB NOR，清除出厂固件、设置和数据分区。

```sh
python3 tools/agent/mt.py device flash --port /dev/ttyACM0 --yes --initialize-nor --monitor
```

日常更新请去掉 `--initialize-nor`。烧录工具根据 USB 序列号跟随 ROM 与应用 CDC 端口的变化。WSL 下可能需要重新转发 USB 设备，并恢复新串口的读写权限。如果写入已完成但启动验证未通过，先检查监视日志。应用串口恢复后，可执行 `python3 tools/agent/mt.py device smoke --port /dev/ttyACM0`，通过一次软件重启重新检查启动状态。

**选配摄像头。** 关机后，将 [ESP-Mosaico 摄像头模块](https://docs.espressif.com/projects/esp-dev-kits/zh_CN/latest/esp32s31/esp-mosaico/user_guide_camera.html)插入左侧 H2，镜头在上、补光灯在下。两版主板均可搭配 V1.2 摄像头板（OV3640）或 V1.4 摄像头板（SC101IOT）。开机后打开「相机」即可预览。挂载 MicroTech 卷后可按快门拍照。「补光 开」在拍照时短暂点亮补光灯，「镜像 开」同时翻转预览和保存的照片。点左下角缩略图可在「相册」中查看刚拍的照片。

**内置 NAND 单独初始化。** 相机、文件、相册和录音使用挂载在 `/media` 的 MicroTech 专用卷。系统会保留无法识别的 NAND 内容。若要建卷，进入「系统设置」→「设备状态」→「存储管理」→「初始化内置存储」。确认可以清除整块 NAND 上的出厂文件、照片等全部内容后，再点「清除并初始化」。操作期间保持供电。

录音至少需要 8 MiB 可用空间。开录时预留 64 KiB 元数据空间后计算可录时长，单次最长 30 分钟，到达界面显示的上限时自动保存 WAV。

**指南针。** 在应用网格打开「指南针」，点「开始校准」。远离磁铁和金属物体，按提示缓慢翻转主板，让屏幕、背面和四条侧边分别朝上，直到出现罗盘。红针指向磁北，数字表示屏幕上沿相对磁北的顺时针方位角，未修正磁偏角。倾角过大或磁场受干扰时，方位读数会暂时隐藏，读数稳定后自动恢复。点「校准」可重新校准。重启后保留校准记录，恢复出厂设置时清除。

在「系统设置」→「关于与维护」连续点五次「MicroTech」进入诊断页，可查看两个磁力计的读数、测试振动马达。V1.0 另有状态灯自检。

### 微雪 S3 和 P4

在仓库根目录运行以下命令，烧录固件和资源并打开串口监视器。按 `Ctrl+]` 退出监视器。

```sh
idf.py flash monitor
```

### 设置向导

在「欢迎使用 MicroTech」页面，选择「在设备上配网」直接输入 Wi-Fi 信息，或选择「手机配网」通过 BLE 配网。连上 Wi-Fi 后点「进入主页」。也可以选择「稍后设置」先离线使用，之后从「系统设置」→「连接向导」重新配网。

### 连接手机

使用支持 [Device Link](https://github.com/MingYuan0415/mt-device-link-contract/blob/main/README_ZH.md) 的手机客户端。在向导中选择「手机配网」，或打开「系统设置」→「蓝牙」→「配对手机」。核对两端显示的[六位数字](assets/readme/p4-pairing.png)，一致后再确认配对。通过向导配网时，等屏幕提示「用手机为设备连接 Wi-Fi」，再从手机发送 Wi-Fi 配置并发起连接。

已绑定的手机重新连接时，蓝牙设置页和控制中心会在认证期间显示「正在验证」，自动恢复期间显示「正在恢复」，认证通过后显示「已连接」。支持文件传输的客户端可以上传和下载媒体卷中的文件。若客户端支持壁纸设置，还可以从手机更换「照片时钟」的壁纸或恢复默认的灯塔插画。

### Mosaico 连接蓝牙耳机

开启蓝牙，让耳机进入配对模式，在「系统设置」→「蓝牙」→「蓝牙耳机」中选择耳机。Mosaico 可以向一副耳机播放音乐，同时通过 BLE 连接手机。设备记住最近使用的五副耳机，重启后手动选择。离开此页会停止搜索。

耳机断开后音乐暂停。手动恢复时，音乐通过已连接的耳机或板载扬声器播放。支持遥控的耳机可以控制播放、切歌和音量。录音和游戏使用板载音频。

### 可选的在线服务

天气和音乐优先使用 Wi-Fi。Wi-Fi 断开或连续传输失败时，若已绑定的手机开启并授权了网络共享，新请求可以通过手机联网。可在「系统设置」→「设备状态」→「联网方式」查看[当前连接方式](assets/readme/p4-phone-route.png)。

- **实时天气。** 运行 `idf.py menuconfig`，进入 `MicroTech product integration`。将 `Weather server base URL` 设为 `mt-server` 实例的 HTTPS 地址，不含路径、查询参数或片段。将 `Weather device token` 设为该服务签发的设备令牌，不含 `Bearer` 前缀。重新构建并烧录后生效。缺少任一项时，天气页显示「服务未配置」。令牌以明文保存在 `sdkconfig` 中，也会编入固件。
- **QQ 音乐。** 联网后打开「音乐」，选择登录方式并扫码，即可浏览歌单、编辑播放队列和查看同步歌词。

## 源码导览

[架构图](assets/readme/architecture-zh.svg)展示了应用和服务如何连接开发板或模拟器。应用管理器负责导航和页面生命周期。表盘和天气应用从 `weather_service` 读取同一份天气数据。录音由 `recorder_service` 负责，切换应用后仍会继续写入媒体卷。

构建时，所选字体和图片会打包进 `res` 分区。备忘录保存在独立的 `data` 分区，详见 [Mosaico 分区表](partitions_16m_mosaico.csv)和 [S3/P4 分区表](partitions_16m_single_app_res_data.csv)。想了解如何裁剪应用，可以参考 S3 的测试产品 [`minimal`](products/minimal/product.cmake)。它只包含表盘、应用目录和设置，关闭了无线功能。

| 想了解的内容 | 阅读入口 |
| --- | --- |
| 启动流程与服务初始化 | [固件入口](main/app_main.c)和[运行时](main/app_runtime.c) |
| 应用选择与资源打包 | [产品清单](products/README_ZH.md)和[内置应用](https://github.com/MingYuan0415/apps/blob/main/README_ZH.md) |
| 页面导航、亮屏恢复和控制中心 | [应用管理器](https://github.com/MingYuan0415/app_manager/blob/main/README_ZH.md)和[服务适配](main/app_runtime_control.c) |
| P4 显示配置 | [应用管理器默认配置](https://github.com/MingYuan0415/app_manager/blob/main/app_core/Kconfig)中的 48 行绘图缓冲区与 PPA 混合加速，以及 [SPI 队列容量测试](tests/configuration/test_product_catalog.py) |
| 音频、网络、存储和传感器 | [中间件](https://github.com/MingYuan0415/middleware/blob/main/README_ZH.md)和[板级支持](https://github.com/MingYuan0415/bsp/blob/main/README_ZH.md) |
| 复现页面与交互 | [模拟器指南](sim/README_ZH.md)、[页面状态](sim/ci/review/spec.json)和[场景用例](sim/ci/scenarios/) |

能安全使用 PSRAM 的缓冲区和任务栈优先放入 PSRAM，为屏幕刷新和音频 DMA 留出连续的内部 SRAM。具体做法见[内存分配原则](doc/code-style.md#9-firmware-memory-placement)和[并发负载下的 DMA 余量检查](doc/verification.md#internal-sram-and-dma-headroom)。

开发和验证流程见[开发指南](AGENTS.md)与[构建及测试指南](doc/verification.md)。模拟器可以验证页面布局和交互，实际无线连接、音频质量、屏幕传输时序和功耗仍需真机验证。

## 许可

MicroTech 是个人兴趣项目，采用 [MIT 许可证](LICENSE)，不提供任何形式的保证、维护承诺或技术支持。
