[English](README.md) | **简体中文**

# MicroTech

MicroTech 是一套基于 ESP-IDF 和 LVGL 的 ESP32 触屏固件。你可以从表盘打开逐小时预报，录音时切到日历查看日期，再从控制中心暂停录音。同一套应用代码运行在两款 Waveshare 开发板和桌面模拟器上。

[设计与实现](#设计与实现) · [硬件支持](#硬件支持) · [快速开始](#快速开始) · [源码导览](#源码导览)

## 运行体验

*以下截图来自桌面模拟器，使用示例数据。点击图片可查看原图。*

| 表盘 · S3 | 逐小时预报 · S3 |
| :---: | :---: |
| [![表盘显示时间、当前气温和逐小时预报入口](assets/readme/s3-home.png)](assets/readme/s3-home.png) | [![逐小时气温曲线和各时段的降水概率](assets/readme/s3-hourly.png)](assets/readme/s3-hourly.png) |

**从表盘看天气。** 秒环每分钟走完一圈。点日期打开日历，点时间进入时钟，点「逐小时」直接查看气温曲线和降水概率。向左滑动表盘，可以打开自己选的常用应用。

| 开始录音 · P4 | 控制中心 · P4 |
| :---: | :---: |
| [![录音页显示开始按钮、可用空间与播放库](assets/readme/p4-recorder.png)](assets/readme/p4-recorder.png) | [![控制中心的录音卡片显示已录制四秒，可暂停或停止](assets/readme/p4-recorder-card.png)](assets/readme/p4-recorder-card.png) |

**离开录音页，录音继续。** 点「开始」后回到表盘，从屏幕顶部下拉打开控制中心，滑到录音卡片就能暂停、继续或停止。录音以 WAV 文件保存在 SD 卡上，可在播放库回听。

| 音乐播放 · S3 | 气泡水平仪 · S3 |
| :---: | :---: |
| [![播放器显示当前曲目、同步歌词、播放进度和队列位置](assets/readme/s3-music.png)](assets/readme/s3-music.png) | [![水平仪用气泡和两个方向的角度显示倾斜程度](assets/readme/s3-level.png)](assets/readme/s3-level.png) |

**音乐播放。** 联网并扫码登录 QQ 音乐后，可以浏览歌单、编辑播放队列、查看同步歌词。

**气泡水平仪。** 水平仪读取 S3 板载惯性传感器（IMU），用气泡和角度显示倾斜方向与幅度，也可以把当前位置校准为水平。

两款开发板的默认固件还提供倒计时、秒表、专注计时、备忘录与待办清单、计算器、SD 卡文件浏览器和「飞鸟」小游戏。

## 设计与实现

构建时，[产品清单](products/README_ZH.md)决定采用哪块开发板、哪种屏幕设计目标，以及编入哪些应用。例如，水平仪需要 IMU，只有 S3 板卡具备这项能力，因此 P4 固件不包含水平仪的代码和资源。

```mermaid
flowchart TD
    product["产品清单"] --> apps["选中的 LVGL 应用与资源"]
    apps --> manager["应用管理与导航"]
    apps --> services["天气、录音等后台服务"]
    manager --> ports["硬件接口"]
    services --> ports
    ports --> board["S3 / P4 板级驱动"]
    ports --> host["桌面模拟器适配层"]
```

**应用切换与页面生命周期。** 每个应用声明入口、页面路由和可选的控制中心卡片。应用目录从注册表生成，应用管理器负责导航。双击 HOME 键可以查看最近任务；切回应用时，应用管理器通过生命周期回调让页面恢复界面和订阅。

**表盘和天气页共享一份数据。** `weather_service` 在后台定位、请求预报并管理缓存。两个页面读取服务发布的只读快照，绘制界面时无需等待网络或解析 JSON。数据过期时，界面会标出状态和已知的更新时间。

**录音任务独立于页面。** 录音页和控制中心卡片向同一个 `recorder_service` 发送命令，读取同一份录音状态。服务在独立任务中持有音频会话并写入 SD 卡，因此回到表盘后录音仍在继续。

## 硬件支持

两款默认产品分别对应以下 Waveshare 开发板：

- `s3_reference` — ESP32-S3-Touch-AMOLED-1.8
- `p4_reference` — ESP32-P4-WIFI6-Touch-LCD-3.5

| 能力 | ESP32-S3 | ESP32-P4 |
| --- | --- | --- |
| 屏幕 | 368 × 448 AMOLED 触摸屏 | 320 × 480 LCD 触摸屏 |
| 无线 | 原生 Wi-Fi 与 BLE | 通过 SDIO 使用板载 ESP32-C6 的 Wi-Fi 与 BLE |
| 电源 | 熄屏、CPU 待机与唤醒、RTC | 仅熄屏，CPU 保持运行 |
| 音频 | ES8311 | ES8311 |
| SD 卡 | SPI | SDMMC |
| 姿态 | 板载 IMU，支持水平仪 | 无 IMU |

P4 的无线功能需要单独烧录 [ESP32-C6 协处理器固件](firmware/c6-cp/README_ZH.md)。如果启动时无法建立 ESP-Hosted 链路，显示和本地服务仍可离线运行。

## 桌面模拟器

模拟器按产品清单编译同一套应用、主题和应用管理器，按所选屏幕尺寸显示。它可以注入天气、音乐和姿态数据，还能通过 JSON-RPC 模拟触摸、读取控件树和截图。这样就能在桌面上复现从表盘打开预报的过程，或检查离线时的提示。

无线连接、真实音频输入输出、屏幕传输时序和待机功耗需要在硬件上验证。详见[模拟器指南](sim/README_ZH.md)。

## 快速开始

先进入已激活 **ESP-IDF 6.1.x** 的终端，准备 CMake 3.22+ 和 Ninja。以下以 S3 为例，P4 请将目标改为 `esp32p4`。

```sh
git clone --recurse-submodules https://github.com/MingYuan0415/MicroTech.git
cd MicroTech
python -m pip install -r requirements-asset-pipeline.txt
idf.py set-target esp32s3
idf.py build
```

已有检出目录时，在仓库根目录执行 `git submodule update --init --recursive` 代替克隆。首次构建也会准备模拟器需要的托管组件和配置文件。

**复现表盘截图**：首次构建后，按[模拟器指南](sim/README_ZH.md)安装宿主依赖。以下命令为所选产品载入示例天气，并输出截图目录，无需开发板、图形桌面或天气服务账号。

```sh
python3 tools/agent/mt.py ui --pages home/root --state current_weather
```

**体验交互**：在图形桌面运行以下命令，使用模拟音乐服务。选择 `1` 启动窗口，选择 `home` 页面，再选 `2` 离线运行。交互模式不会自动载入上面的示例天气。

```sh
SIM_MUSIC_BACKEND=fake python3 sim/dev.py
```

**在开发板上运行**：连接目标板，在仓库根目录执行 `idf.py flash monitor`。首次启动可在连接向导中选择手机配网或在设备上输入 Wi-Fi 信息。

**启用实时天气（可选）**：选定目标后执行 `idf.py menuconfig`，在 `MicroTech product integration` 中配置 `Weather server base URL`（`mt-server` 的 HTTPS 地址，不含接口路径）和 `Weather device token`（该服务签发的设备令牌，不含 `Bearer ` 前缀），然后重新构建并烧录。缺少任一项时，天气页显示「服务未配置」。令牌以明文保存在 `sdkconfig` 中，也会编入固件。

## 源码导览

- [固件入口](main/)与[产品清单](products/README_ZH.md)：查看启动时如何装配服务，以及构建时如何选择应用。
- [内置应用](https://github.com/MingYuan0415/apps/blob/main/README_ZH.md)与[应用管理器](https://github.com/MingYuan0415/app_manager/blob/main/README_ZH.md)：从页面实现追踪到导航、任务切换和控制中心。
- [中间件](https://github.com/MingYuan0415/middleware/blob/main/README_ZH.md)与[板级支持](https://github.com/MingYuan0415/bsp/blob/main/README_ZH.md)：查看网络、音频、存储和电源服务如何使用硬件。
- [Device Link 协议](https://github.com/MingYuan0415/mt-device-link-contract/blob/main/README_ZH.md)：了解 BLE 配网与位置共享。
- [开发指南](AGENTS.md)与[构建及测试](doc/verification.md)：查阅工程约定，按改动范围选择验证命令。

## 声明与许可

MicroTech 是个人兴趣项目，不提供任何形式的保证、维护承诺或技术支持。项目采用 [MIT 许可证](LICENSE)。
