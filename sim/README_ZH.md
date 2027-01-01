[English](README.md) | **简体中文**

# MicroTech LVGL 宿主模拟器（sim）

本目录是独立 CMake 工程，不接入根 ESP-IDF 构建；渲染 `layers/` 真实 UI 代码，供开发
调试、Agent 驱动与 CI 回归使用。本 README 是模拟器的唯一使用与契约文档。

## 前置条件（WSL2 / Debian / Ubuntu）

```sh
sudo apt install build-essential cmake ninja-build python3 python3-pip \
    libsdl2-dev libcurl4-openssl-dev libsndfile1
# 可选的 real 音乐后端通过 dlopen 使用运行库 libsndfile1，不需要开发头文件。
# 资源与审查依赖（Pillow/PyMuPDF/pypng/lz4）建议装入 IDF 虚拟环境（系统 python3
# 可能没有 pip 与这些包）：
source ~/esp/esp-idf/export.sh
python -m pip install -r requirements-asset-pipeline.txt
```

递归检出子模块并正常构建固件，即可准备 `managed_components` 并生成
`build/config/sdkconfig.h`。生产固件与模拟器始终使用 `libs/mtfont` 子模块及其
LVGL 9.6 适配层，并通过资源清单使用共享的 `app_theme/assets/font.mtf` 字体。
无需本地路径参数，无需 FreeType 代码或 FreeType 开发包。

模拟器使用所选固件的 SDK 镜像以及托管的 LVGL、cJSON 和 libpng。

## 构建

```sh
cmake -S sim -B build/sim -G Ninja -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
cmake --build build/sim
```

LVGL 选项（DEMOS/EXAMPLES/THORVG=OFF、`LV_BUILD_CONF_PATH`）已在
`sim/CMakeLists.txt` 内固化，命令行无需重复传。

模拟器先从根工程固件构建产物读取产品，缺失时使用已配置目标的默认产品。
两者都不存在时默认使用 Mosaico。`build/mt_product_profile.h`
提供 `MT_PRODUCT_NAME`，所选板卡的 `MT_BOARD_DISPLAY_PROFILE` 头文件提供屏幕像素尺寸。
framebuffer、SDL 窗口、PNG 编码器和 agent 几何均跟随该编译期面板；产品的板卡
同时决定 `SIM_STANDBY_SUPPORTED`。Mosaico 模拟 480 × 480、30 Hz 的面板，
水平按 4 像素、垂直按 2 像素对齐，不模拟硬件 TE 时序。
可用 `-DSIM_PRODUCT=<product-id>` 显式选择其他产品。分辨率仍由该产品的板卡清单决定。`SIM_MOSAICO_REVISION` 默认 V1.2，设为 `1.0` 时启用状态灯自检。
两个版本均模拟振动马达和两个磁力计。
共用场景可以用语义动作、百分比坐标和当前面板边界。
`sim/ci/run_ci.sh` 默认 `SIM_PRODUCT=mosaico_reference`，可通过环境变量
`SIM_PRODUCT` 或 `--product` 选择产品。`mt.py ui` 默认跟随根工程的固件产品。
`mt.py ui --product <id>` 和 `mt.py sim --product <id>` 使用
`build/sim-gate/` 下对应产品的 fake 构建。
`mt.py sim --product mosaico_reference --scenario <name>` 可用 `ai_key`、
`power_menu`、`diagnostics_v10`、`nand_initialization` 和 `nand_recording`。

```sh
cmake -S sim -B build/sim-p4 -G Ninja -DSIM_PRODUCT=p4_reference
cmake --build build/sim-p4
cmake -S sim -B build/sim-minimal -G Ninja -DSIM_PRODUCT=minimal
```

规范的多产品构建命令为：

```sh
python3 tools/agent/mt.py build sim
```

何时必须执行见 [`doc/verification.md`](../doc/verification.md)。成功时写入
`build/sim-gate/build-context.json`，记录每个配置的 product、panel
和二进制 SHA-256。`mt.py sim` 和 `mt.py ui` 各自只构建所选产品，在构建锁内把
清单写在产物旁边。每次运行将该清单复制到证据目录。`--no-build` 核对产品、
二进制与配置哈希，不会改写构建来源。若现有清单为旧版本，去掉 `--no-build`
运行一次原命令，即可在构建时记录第 2 版模拟器清单。`target` 标明所模拟产品的板卡，
`config_target` 标明实际编入的配置镜像来自哪个目标；旧清单没有该字段时显示 `unknown`。
两者不同不影响产品组合测试，两者相同也不代表已验证 IDF 固件。

使用空白 NVS 时，具备无线能力且安装了 Setup 的产品启动后进入首次使用向导。
`--setup-complete` 仅将这类产品的待引导状态预置为已完成。页面审查、指定目标的开发会话
和普通场景使用该参数。直接向模拟器传入 `--navigate <app_id>` 时，仅本次启动跳过向导，
不会将引导标为已完成。`setup_phone`、`setup_local`、`setup_storage` 和 `setup_skip`
场景从空白 NVS 的待引导状态开始，通过模拟蓝牙和 Wi-Fi 事件验证进入 Home 的真实导航流程，
包括已保存网络列表已满的情况。

`python3 tools/agent/mt.py sim --product minimal --scenario offline_boot`
检查冷启动进入 Home、首次引导已推迟，以及网络、天气和音乐均未联网。无无线能力的产品接受
`sim.set_wifi` 的 `disconnected` 请求，拒绝 `connected`；在开发助手中选择联网也会保留离线会话。
该产品用于验证组合，不是最低内存固件。

## 日常开发（推荐入口）

```sh
python3 sim/dev.py
```

数字菜单只保留人类日常几件事：启动窗口（可选直达某页，联网/离线；真实音乐后端
默认联网）、截图页面、重置设备状态、重新编译（增量，会话运行中会提示重启生效）。
`dev.py` 默认选择真实音乐后端；设置 `SIM_MUSIC_BACKEND=fake` 可回到确定性 fake
后端。退出（0 或 Ctrl+C）统一先停止
模拟器会话。第一个开发会话使用端口 5002 和 `build/sim-real/dev_nvs`、
`build/sim-real/shots`、`build/sim-real/data`（`SIM_MUSIC_BACKEND=fake` 时为
`build/sim/...`）；如果端口已被占用，后续启动会自动分配独立端口，并使用
`build/sim/instances/<port>/` 下的状态。可用 `SIM_AGENT_PORT=N` 请求固定端口；驱动自动分配的会话时，
将该端口传给 `simctl.py` 的 `--port N`。无图形显示环境时启动自动转无头驻留。
CI 回归与审查快照使用 `sh sim/ci/run_ci.sh [--scenario NAME]... [--log-dir DIR] [--no-build] [--jobs N] [--keep-going]`。开发会话使用不同端口和实例状态；每次 CI 执行也分配
独立端口及 NVS/SD/数据/截图目录。`--no-build`、`--jobs` 与 `--keep-going`
的语义见「回归」一节。页面审查默认分配独立端口和运行目录；
仅在使用 `--no-launch` 有意连接现有会话，或需要固定端点时才显式传入 `--port`；可用
`mt.py ui --pages ... --state NAME --no-build` 只针对单个状态调试。加上 `--save-trees`
可将每个状态滚动前的首屏 LVGL 合成树保存到截图目录的 `*.tree.json`。
联网会话使用宿主机真实 HTTP/HTTPS；
离线无头会话使用 CI 时钟，不会发起天气请求。运行期间持有构建目录锁，防止采集过程中切换产品。

开发入口同时记录会话启动时的 `DISPLAY`、`WAYLAND_DISPLAY`、`XDG_RUNTIME_DIR` 和
`SDL_VIDEODRIVER`。远程桌面重连或切换图形会话后再次启动时，如果旧 PID 已确认是本项目
且显示环境发生变化，会自动停止旧会话并在当前环境重新启动；无法读取旧进程环境时只提示，
不会误终止其他进程。需要时可显式选择 SDL 后端：
`SDL_VIDEODRIVER=wayland python3 sim/dev.py` 或
`SDL_VIDEODRIVER=x11 python3 sim/dev.py`。Agent 截图验证的是 LVGL framebuffer，
不等同于桌面窗口已经正常呈现；SDL 窗口、renderer 或呈现步骤失败时请查看
`build/sim/dev_session.log`。

窗口启动后使用固定的面板尺寸，不响应边缘拖拽；需要改变显示倍率时使用
`--window-scale N` 启动模拟器。

## 运行

```sh
# 无头（WSL / Agent / CI 默认路径；DISPLAY 为空时自动回落 dummy）
SDL_VIDEODRIVER=dummy ./build/sim/microtech_sim --headless --ci \
    --res-dir build/sim/sim_res_fs --agent-port 5002

# 窗口预览（需 WSLg 或 X 服务器）
./build/sim/microtech_sim --res-dir build/sim/sim_res_fs --agent-port 5002

# 冒烟：运行 N 次模拟器循环，经 mailbox 导航到指定 app 后退出
./build/sim/microtech_sim --headless --res-dir build/sim/sim_res_fs \
    --nvs-dir build/sim/sim_nvs --frames 60 --navigate weather \
    --out-dir build/sim/shots
```

CLI：`--headless`、`--ci`、`--res-dir <staged 资源目录>`、`--nvs-dir <NVS 目录>`、
`--agent-port N`、`--window-scale N`、`--out-dir <截图目录>`、`--frames N`、
`--navigate <app_id>`、`--screenshot NAME`、`--brightness N`、`--key <name>,<action>`、
`--swipe x1,y1,x2,y2[,steps]`、`--ci-step N`。`--frames N` 在 CI 中每次推进 33 ms，
非 CI 中每次泵事件并呈现；`0` 表示驻留。截图只有显式指定 `--screenshot` 才生成，
未指定 `--out-dir` 时写入当前目录，否则写入该目录。
模拟存储（天气快照缓存及其它运行时数据文件）以 `SIM_DATA_DIR` 为根目录，默认是
进程工作目录下的相对目录 `sim_data`，因此直接运行二进制会把它留在仓库根目录。
各启动入口将产物统一收拢到 `build/` 下：`sim/dev.py` 真实后端使用
`build/sim-real/data`（fake 后端使用 `build/sim/data`）并跨
重启保留，与真机保留 `/data` 的语义一致；`sim/ci/run_ci.sh` 与
`sim/tools/review_pages.py` 则为每条场景或每次审查会话分配各自的空目录，因为残留的
快照会让下一次冷启动直接带上上一条场景的天气，使其空态断言失败。
Agent 协议（TCP JSON-RPC，默认 `127.0.0.1:5002`）见
`sim/tools/simctl.py`。

## 天气联调（联网实时数据）

`--ci` 会话的 HTTP 数据面是脚本独占的（未注册 URL 视作离线），只能用
`sim.set_weather` 灌入 `sim/ci/fixtures/*.json` 做确定性回归，**不会联网**。要在
模拟器里看**实时天气**，用非 `--ci` 模式（`python3 sim/dev.py` 的联网会话，或裸
`--headless` 无头驻留），并注意：

- 先 `sim.set_wifi {connected}`（`simctl set-wifi connected`）让 connectivity 就绪；
- **等待天气服务完成抓取**：约 20 s 起陆续出现数据，location→current/alerts/hourly/
  daily 全部取齐并稳定为「更新于…」通常需要 **1–2 分钟**；在此之前短暂显示
  `服务降级` 等服务状态属抓取过渡态，**不是缺陷**，不要据此下结论；
- **默认直连，不要加代理**：加代理会改变出口 IP，导致定位漂移（例如落到境外城市），
  结果与真机/直连不一致；仅当直连确实不通时才临时启用代理；
- 长时间无数据时，依次检查 `sim.ping` 的 `network_ready`、天气状态与
  `build/sim/dev_session.log`。

天气服务按宿主机时钟（`weather_service_port_now_seconds` → `time(NULL)`）记录各数据集
的接收时刻并计算缓存年龄。`sim.set_time` 调整应用时钟，影响本地日期、天空昼夜、
逐小时预览和单条预警的生效时间。`weather_alert_window` 场景用同一份数据验证预警
跨时段变化。断网后的缓存过期逻辑由 `weather-service` 宿主测试覆盖。

## 编译进 sim 的真实源码

- app_manager：app_core 全部运行时 `.c` + app_theme（`app_manager_persistence.c`
  未编，工厂重置不清理持久化按键）；`HOST_TEST` 不定义，mailbox 在
  LVGL worker 的 `lv_timer` 上排空（与真机一致）。
- apps：由产品清单（`products/<product>/product.cmake`，与固件和交叉层套件共用同一解析器）选中的内置 App 与共享 UI 源作为可执行文件源编译，配合 `sim/cmake/app_builtin_apps.ld`（`-Wl,-T`）保住 `.app_manager_apps` 链接段（注册表只发现被选中的 App；`apps_persistence.c` 只被 `main/app_runtime.c` 使用，sim 不编）。
- middleware：mt_log、event_bus、nv_storage（文件后端 `sim_nvs`）、timer_service、
  power/imu/weather/time/chore/onboarding/factory_reset/connectivity/wifi/recorder、
  `sd_storage_service` 和 `file_service` 业务真源。audio、SD 板级 adapter 与
  device_link 保留 `ports/fakes/`；SD 文件真实存放于宿主目录，普通卸载不移动或
  删除目录，容量来自 `statvfs`（CI 可固定）。录音命令由真实宿主 worker 异步执行，
  列表查询只读取缓存；共享 SD revision 驱动重扫，不重启录音服务。
- 不编：`system_pm`、`ble_runtime`、`wifi_service_idf_port.c`、
  `time_service_port.c`、BSP 源码（sim_bsp 提供 `bsp_hal.h` 三契约与
  DISPLAY|TOUCH|INPUT 能力面）。`main/` 仅编 `app_product_config.c`，运行时由
  `sim/runtime/sim_runtime.c` 顶替 `main/app_runtime.c`。

**sim 不覆盖的边界**（需上板验证，宿主测试不替代）：BLE 射频/配对/GATT、
Wi-Fi 扫描与关联/RSSI、真实音频 I2S 链路、`system_pm` 待机/深睡、SD FAT 格式化
与挂载失败语义、RTC 闹钟、DMA/QSPI 时序、factory reset 的实际重启。CI 上报
固定容量，SD 为 8 GiB（6 GiB 可用），Mosaico 的 NAND 默认总量与可用空间均为 112 MiB。

## Real 音乐后端（可选）

默认 CMake 构建继续使用确定性的 fake 音乐服务；`dev.py` 默认选择 real 后端。
如需在宿主上跑真实 QQ 音乐服务和
解码器，可单独配置：

```sh
cmake -S sim -B build/sim-real -G Ninja -DSIM_MUSIC_BACKEND=real
cmake --build build/sim-real
SDL_VIDEODRIVER=dummy ./build/sim-real/microtech_sim --headless \
    --res-dir build/sim-real/sim_res_fs --nvs-dir build/sim-real/nvs \
    --agent-port 5002 --frames 0
```

该后端编译真实的 `music_service.c`、`music_catalog.c` 与 `music_auth.c`，包含真实 QQ/微信
HTTPS 流程；设备流实现替换为 `sim/ports/sim_music_stream.c`，JPEG 封面解码器替换为
`sim/ports/sim_jpeg_dec.c`（stb_image）；适配器用 libcurl 下载真实 CDN URL，用宿主 `libsndfile.so.1`（`dlopen`）
解码真实 MP3/FLAC，再把 PCM 写入模拟器的 fake audio service。不模拟
扬声器、I2S、ES8311 或 PA。

QR 登录仍需要手机实际扫码一次；凭据保存在本次会话的 NVS 目录，因此
使用同一 `--nvs-dir` 重启后会自动登录。用
`python3 sim/tools/simctl.py music status` 查看状态；`music login qq`、
`music refresh`、`music play_pause` 等 `sim.music` 动作驱动真实服务。
登录页可见时，`music qr_save` 可把当前二维码/画面保存到本次会话的截图目录，
供手机扫描；传入路径可覆盖默认位置。
该后端只用于非 CI 会话：`--ci` 会把所有未注册 URL 当作离线。
`sim/tools/music_flow.py` 驱动会等待扫码、检查账号资料与侧边栏身份、打开
第一条真实歌单、播放歌曲，并检查暂停/继续、上一首/下一首、队列与歌词页面；
运行方式为
`python3 sim/tools/music_flow.py --port 5002`。确定性 fake 后端可用
`sim/ci/scenarios/music_login_flow.json` 走完退出登录 → 开屏检查 → 登录方式 →
QQ 二维码 → 已扫码 → 登录成功 → 侧边栏，全程不需要手机。设备的
`music_stream.c` 解码/传输路径在此模式下不编译，最终仍以上板验证为准。

## 已知设备语义要点（踩坑记录）

- 桌面 LVGL 构建定义 `LV_KCONFIG_IGNORE`，`lv_conf_kconfig.h` 的
  `CONFIG_LV_USE_CLIB_* → LV_USE_STDLIB_*` 映射被编译出去：`lv_conf.h` 必须
  直接给 `LV_USE_STDLIB_MALLOC/STRING/SPRINTF = LV_STDLIB_CLIB`。
- LVGL worker 必须经 sim 的 `xTaskCreatePinnedToCore("lvgl", ...)` 创建：
  mailbox 用 `xTaskGetCurrentTaskHandle()` 捕获 worker 身份。

## 资源管线

`sim/cmake/resources.cmake` 包含共享的 `cmake/mt_app_resources.cmake`（与固件同一
规则）与两个清单文件 `layers/apps/resource_manifest.cmake`、
`app_theme/resource_manifest.cmake`。共享构建流程按所选面板计算 SVG 的目标尺寸，
栅格化后由锁定的 `managed_components/lvgl__lvgl/scripts/LVGLImage.py` 转换为未压缩 BIN。
声明为不透明的背景使用 `RGB565`，其余图片使用 `RGB565A8`。
构建时将文件暂存到 `build/sim/sim_res_fs/`，并用
`gen_res_meta.py` 生成 `sim_res_meta.h`（文件数 + 与 `spiffs_assets_gen.py` 同算法的
mmap 校验和）。与设备一致性核对：

```sh
# 仅在模拟器与设备构建选择同一产品时执行。
diff -rq build/sim/sim_res_fs build/esp-idf/main/app_res_fs   # 字节一致
python3 sim/cmake/gen_res_meta.py \
    --assets-dir build/sim/sim_res_fs --output /tmp/meta.h \
    --check-res-bin build/mmap_build/app_res_fs/res/res.bin   # 校验和 parity
```

## Kconfig 自动同步与配置防漂移

`SIM_FIRMWARE_BUILD` 指定固件构建目录，默认指向根工程的 `build/`。
模拟器矩阵和显式指定产品的命令优先使用该产品已成功完成的独立 IDF 构建。
固件 CMake 缓存指定提供 `managed_components` 的工程。配置校验和暂存资源比对
也使用这份固件构建。

每次配置 CMake 时，`sim/cmake/gen_sdkconfig.py` 都会把固件头文件
`config/sdkconfig.h` 中的宏复制到模拟器的 `gen_inc/sdkconfig.h`。
CMake 跟踪固件头文件、缓存、所选配置文件和 `sdkconfig.defaults` 的变化。
CMake 从固件的 `CMakeCache.txt` 读取 `SDKCONFIG`，缺少该项时使用该工程的
`sdkconfig`。显式指定目标构建时，校验使用对应的 `build/sdkconfig.<target>`。
生成脚本对照固件头文件，逐项检查源码引用的 `CONFIG_*` 和全部 `CONFIG_LV_*`
的值。发现差异时配置停止，只列出键名并提示运行 `idf.py build`。
生成的头文件和模拟器二进制可能包含私有天气配置，仅保留在本地。

```sh
python3 sim/ci/check_lv_conf.py   # lv_conf.h ↔ 生成 mirror ↔ defaults ↔ 设备 autoconf
```

模拟器将 LVGL 配置与生成的镜像、默认值和设备配置逐项核对。
`check_lv_conf.py` 检查 `LV_USE_FREETYPE` 和 `LV_FREETYPE_USE_LVGL_PORT` 均已禁用，
同时核对画布、快照、图像和文件系统选项。

## Agent 桥

不传 `--sd-dir` 时，每次启动在绝对路径 `TMPDIR`（否则使用 `/tmp`）下创建独立的
`mt-sd-XXXXXX` 沙箱，只有该实例
拥有的沙箱允许模拟格式化。显式 `--sd-dir DIR` 仍可浏览、录音和删除，但格式化
返回不支持；普通工作目录不会被格式化。录音完整路径预算为 192 字节（含 NUL），
文件管理的完整后端路径预算为 1024 字节。

`SIM_MOSAICO_NAND=uninitialized` 会阻止 NAND 正常挂载。只有使用实例拥有的临时
后备目录（未传 `--sd-dir`）时，才能经 Settings 确认执行模拟初始化；显式
`--sd-dir` 永远不会被格式化。未初始化的私有目录预置 `REC_original.wav`，用于检查数据保留。
Mosaico 拒绝直接通过 `sim.sd` 发起格式化。
`SIM_MOSAICO_NAND=low_space` 上报 16 MiB 可用空间，用于验证录音的 4 分 21 秒上限。
这些模拟容量不会给宿主文件系统设定配额。

当电池记录为空时，`SIM_BATTERY_HISTORY=demo` 写入 7 天带日期的历史，
`SIM_BATTERY_HISTORY=offline` 模拟上次开机未校时的记录。
Mosaico 模拟器的设计容量为 65 mAh，初始满充容量为 75 mAh。剩余容量四舍五入到整数 mAh，电量 82% 时显示 62 mAh。
`SIM_BATTERY_PROFILE=default` 模拟 Mosaico 电量计使用未匹配的 3000 mAh 出厂参数。
场景运行器为每个场景分配独立的数据目录。

```sh
python3 tools/agent/mt.py sim --product mosaico_reference --scenario battery_history
python3 tools/agent/mt.py sim --product mosaico_reference --scenario battery_capacity --scenario battery_default_profile
```

`sim.sd` 的 `album` 操作在 DCIM 中生成 24 个文件，其中包含一张损坏图片，供相册场景及页面审查使用。

`sim.sd` 支持的 mount/umount/format 经真实文件 worker，维护请求绑定提交时的代次。
fail_mount/fail_format/fail_space 注入失败；fault 报告介质故障用于恢复验证。
fixture 在卷内创建有界中文目录与多页长名称文件，供 UI 审查；write/clear 修改录音
目录时持 MAINTENANCE 并发布 SD revision，录音占用期间拒绝执行。

`--agent-port N`（默认 5002，仅绑 127.0.0.1）。协议为逐行
JSON-RPC：`{"id":1,"method":"sim.ping","params":{...}}` →
`{"id":1,"ok":true,"result":{...}}`。

方法：`sim.ping`、`sim.step {ms}`（33 的倍数，仅 CI）、`sim.wait_idle
{timeout_ms}`（帧哈希连续 2 步不变 + `lv_anim_count_running()==0`；暂停时返回顶层
`error`）、
`sim.screenshot {name,wait_idle}`、`sim.tree {include_layers?}`（绝对坐标 +
`LV_PART_MAIN` 计算样式 + 类型值 + 图像语义 ID；`include_layers:true` 时在
`overlays` 数组按绘制顺序包含 top 和 sys 层。每层的 `covers_screen` 表示 LVGL
是否在该层找到完全遮住视口的对象。任务切换器位于 sys 层）、`sim.find {query,limit?,
include_layers?,visible_only?}`（扁平字段查询，只返回匹配节点的浅层摘要、`total`
和 `truncated`）、`sim.inspect {layer?,path,depth?,max_nodes?}`（指定路径子树）、
`sim.hit_test {x,y}`（最上层触摸目标）、`sim.query_geometry {x,y}` 或
`{layer,path}`（坐标、内容区、点击区、滚动和溢出状态）、`sim.touch {action,x,y}`、
`sim.key {button,action}`
（press/release/click；此方法与 `--key <name>,<action>` 在 Mosaico 上使用 `ai`（F1）
和 `boot`（F2），在 S3/P4 上使用 `boot`（F1）和 `power`（F2）。按住满 1000 ms 的
LVGL 时间产生一次长按，松手时省略单击）、`sim.screen_off`（请求熄屏，Mosaico 可按 AI 或 BOOT 键唤醒）、`sim.navigate {app}`（投 mailbox，不阻塞）、`sim.apps`
（已注册 App 列表，另含 `active_page`、`page_stack_valid`、
`page_stack_transitioning`、`page_stack_stable` 和完整的保留 `music_pages` 栈；
普通模式同步查询 UI worker，CI 在每步和 idle 等待后刷新 UI worker 捕获，避免步骤
门控阻塞 RPC；仅当快照有效且无 transition/recovery 时 `page_stack_stable` 为真）、
`sim.set_time {epoch,trust_time?}`（总返回 `time_quality`；`trust_time:true` 还会把 app 时钟标记为手动可信，缺省只改确定性测试时间）、
`sim.set_power {voltage?,pct?,charging?,vbus?,full?,available?,current_ma?,eta_minutes?,gauge_mask?}`
（除 `available:false` 模拟读取失败外，需给出 0..65535 mV 的 `voltage` 或 -1..100 的 `pct`。
电池服务将 -1 或省略的 `pct` 视为无电池。`charging`、`vbus`、`full` 默认为 false，
`available` 默认为 true。Mosaico 还支持有符号 16 位 `current_ma`，正数表示流入电芯，
`eta_minutes` 取 0..65534，0 表示无估计值，`gauge_mask` 的位按 `power_gauge_metric_t`
定义，取 0..1023。默认电流在充满时为 0 mA，充电时为 +63 mA，外部供电且空闲时
为 0 mA，其他情况为 -86 mA。充电和放电的默认预计时间分别为 22 和 36 分钟，
默认启用全部电量计字段）、
`sim.set_wifi {state,phone?}`（connected/disconnected，更新 Wi-Fi 路由与天气代次。设置 `phone:true` 可模拟手机共享可用。连接 Wi-Fi 时优先直连，Wi-Fi 断开时使用前一步 `sim.set_time` 提供的 UTC 模拟手机校时。CI 连接 Wi-Fi 时若时钟尚未校准，使用模拟时钟作为手动时间供合成 HTTPS 数据使用）、`sim.camera {mode?}`（把 camera fake
切到 `normal`/`missing`/`start_failed`/`interrupted`/`starting` 并返回 `mode`、`active`、
`borrowed`、累计 `frames`、本次会话借出帧数 `session_frames`（start/stop 清零，切模式不清零）、
`starts`（失败的 start 尝试也计入，同一活跃 session 幂等 start 不计）、`stops`（仅成功停止计入）；
场景的 `camera` 步骤还可断言 `active`/`borrowed`/`min_session_frames`/`starts`/`stops`/
`min_frames`。用 `python3 tools/agent/mt.py sim --product p4_reference --scenario camera_preview`
检查 P4 预览生命周期。用 `python3 tools/agent/mt.py sim --product mosaico_reference --scenario camera_module`
检查方屏取景、中断恢复、镜像、补光和相册跳转。Mosaico 模拟器会调亮一帧来模拟拍摄补光）、
`sim.set_imu {pitch,roll}`（度）、`sim.set_compass {mode,heading?}`（仅 Mosaico）、
`sim.set_weather {endpoint,status,body,retry_after_seconds?,refresh?}`
（灌 sim_http 脚本表；`retry_after_seconds` 非零时按上限内的值发出 `Retry-After`；
`refresh` 默认为 true，设为 false 可只替换夹具而不请求刷新；CLI 对应
`--status`、`--retry-after`、`--no-refresh`）、`sim.pause {enabled}`、
`sim.music {action}`（`status`、`login`、`cancel_login`、`logout`、`refresh`、
`play_pause`、`next`、`prev`、`stop`、`set_mode`；fake 构建还接受
`fixture {name}`，以及 `scan`、`confirm` 推进扫码与登录成功；可选的 real 后端还接受
`play_url` 与 `stream_status` 用于解码器自查）、
`sim.set_wifi_profile {ssid, password?}`（经生产接口
`connectivity_manager_request_save_profile` 保存一条已保存网络，使 UI 评审可在
无 BLE 配网的情况下构造多网络列表；省略 password 时保存开放网络）、
`sim.start_wifi_sweep {ssid?, power_on?}`（经生产管理器连接。指定 `ssid` 时只连接该已保存网络；
省略时，`power_on: true` 使用用户开关，否则发起一轮已保存网络连接）、
`sim.complete_wifi_connection {ssid}`（为匹配的连接提交关联和 IPv4 事件，等待管理器报告 `10.0.0.1`）、
`sim.set_wifi_scan {records, request?, trigger?, wait_scan?, status?}`（灌 port
扫描记录；`trigger` 注入真实 SCAN_DONE，`wait_scan` 轮询 port 扫描窗口确保事件
落在扫描中，`request` 先经 connectivity_manager 发起一次扫描）、
`sim.sd {action: mount|umount|write|clear|list|svc, name?, seconds?}`（挂载/
卸载宿主目录卷、合成静音 WAV、清空、列目录、读 recorder 服务缓存索引与
generation；`svc` 同时返回目标路径列表、operation_id/pending/last_error、
当前存储及已发布索引的 generation/revision，用于核对异步终态和同路径替换保护）、
`sim.nvs {action: get|set|get_u8|set_u8|erase, key, value?}`（真 nv_storage
访问：字符串动词走字符串 API，`_u8` 走标量 u8 API）、`sim.connectivity`
（connectivity_manager 与 wifi_service 状态、扫描缓存快照，以及以
`attempt_index`/`attempt_total` 上报的回退游标）、`sim.switcher {get?|action?}`（任务切换器可见性/显示/清空）、
 `sim.control_center {get?|action: show|hide}`（控制中心可见性/打开/关闭；顶部下拉手势
 也可用 `sim.touch` 的 `down`/`move`/`up` 或 CLI 的 `--swipe` 复现）、
`sim.set_bluetooth {available?,enabled?,bound?,active?,client_connected?,window_remaining_ms?,
authenticated?,control_ready?,recovery_pending?,fast_reconnect?,activity_flags?,repair_needed?,headset?}`、
`sim.offer_pairing {token?,passkey?}`、`sim.exit`。客户端：
`python3 sim/tools/simctl.py <command>`；查询客户端还接受
`simctl find`、`simctl inspect`、`simctl hit-test` 和 `simctl query-geometry`。

在 Mosaico 上，`sim.set_bluetooth` 的 `headset` 支持 `idle`、`scanning`、
`empty`、`found`、`connecting`、`connected`、`unsaved`、`reconnecting`、`failed`、
`forget_failed`、`scan_failed`、`media_failed`、`cleanup` 和 `disabled`。
`unsaved` 模拟历史记录保存失败、重新扫描后仍保持连接的耳机。
未绑定手机时可用 `repair_needed` 显示升级提示。
[耳机场景](ci/scenarios/mosaico_reference/headset.json) 使用模拟设备验证设置页导航和操作。

`sim.set_compass` 模拟 Mosaico 的两颗磁力计。`heading` 为顺时针角度，省略时为 0 度，
取值必须在 `[0,360)` 内。CLI 命令为
`python3 sim/tools/simctl.py set-compass <mode> [heading_deg]`。
`normal` 和 `single` 使用 `sim.set_imu` 设定的 `pitch` 与 `roll`，`single` 还会停用第二个磁力计。
`missing`、`imu_missing`、`strong` 和 `conflict` 用于模拟传感器中断、干扰和读数不一致。
`motion` 模拟手持设备快速旋转并加速移动的状态。
`default` 恢复静态诊断读数。要测试校准和保存流程，先选择 `normal`，
再打开「指南针」并点按「开始校准」。校准期间运行
`python3 sim/tools/simctl.py set-compass sweep 45`。模拟器会在 72 次磁力计轮询
（约七秒）内依次让六个面朝上，随后自动返回方位角为 45° 的 `normal` 模式。
`faces` 模式在每个面只提供一个姿态，并保持最后的姿态，可检查样本不足时的引导。
`stuck` 模式按相同的扫转轨迹采样，将第二颗磁力计的 Z 轴固定为零，可检查单传感器校准。
`overflow` 模式模拟第二颗磁力计原始读数溢出，切回 `normal` 可恢复配对采样。
`rear_overflow` 在六面扫转中仅在屏幕朝下时模拟第二颗磁力计溢出，可验证补采与单传感器校准。

已绑定时将 `client_connected` 设为 true，默认将 `authenticated` 和 `control_ready`
都设为 true。将其中一项显式设为 false 可模拟验证中或等待 App 就绪。`recovery_pending`
会清除这两个状态。`fast_reconnect` 仅在配对窗口外且未连接时生效。活动位 1、2、4、8
分别表示文件、网络、播放和诊断。

天气服务初始化后，`sim.ping` 会包含 `weather_generation` 和 `weather_result`。
`sim.ping` 还返回 `network_ready`、`weather_state`、`weather_failure`、`active_app`、
`ci`、`frames` 和 `paused`，以及 `agent_api_version`、`product`、`target`、
`panel {width,height}`、`pid`（可用时为主机进程号）和 `music_backend`。CI 会话与暂停期间 `active_app` 恒为
`null`（生命周期查询会经 mailbox 阻塞），此时改用 `sim.tree`/`sim.find`/`sim.switcher`
判断当前页面。
`simctl` 无法连接时会快速失败并提示启动 `python3 sim/dev.py`；端口冲突时先停止
开发会话再运行 CI。真实联网请求失败时，优先检查 `network_ready`、天气状态和
`build/sim/dev_session.log`。

失败响应使用顶层 `error`，不带 `result`；成功响应使用 `result`。`sim.wait_idle`
暂停时返回 `error: "adapter paused"`；`sim.screenshot` 默认先等待稳定，暂停画面需
显式传 `wait_idle:false`。

## 控件树

`sim_agent_tree.c` 在锁内遍历 `lv_screen_active()`。节点字段包括：

| 字段 | 内容 |
| --- | --- |
| `type` | `lv_obj_class` 的名称（如 `lv_label`） |
| `coords` | 绝对屏幕坐标 `x,y,w,h` |
| `flags` | `visible` / `hidden` / `clickable` / `scrollable` / `floating` / `overflow_visible` |
| `state` | `pressed` / `checked` / `focused` / `disabled` |
| `styles` | `LV_PART_MAIN` 的颜色、透明度、边框颜色/宽度/透明度、圆角、padding、行列间距、行高、`ext_click_pad`，以及允许溢出时的 `ext_draw_size` |
| `children` | 子节点数组 |

label 额外提供 `long_mode`（`0 WRAP / 1 DOTS / 2 SCROLL / 3 SCROLL_CIRCULAR /
4 CLIP`）、`max_lines`、`line_space`、`content_h`、`lines_complete` 和 `lines`。
`content_h` 是扣除 LVGL 样式间距后的文本可用高度。`lines` 按渲染结果切分。
每一项的 `text` 是该行原文，`w` 是该行像素宽。每个 label 最多导出 128 行。
超过上限或分配失败时，`lines_complete` 保持为 `false`。行导出不影响源文本。
`lines_complete: true` 表示行数组完整；空 label 对应 `lines: []` 和 `true`。
`text` 仍是未自动断行的原文；DOTS 模式下已被 LVGL 原地替换的尾部 `...` 会同时
出现在 `text` 和 `lines` 中（这是检测截断的依据）。image 提供 `image_semantic_id`。
对内置图片，该字段为基础 ID，`image_variant` 表示所选版本，`image_width` 和
`image_height` 是源图像素尺寸。原尺寸绘制时 `image_scale_x` 和 `image_scale_y` 均为 256。
slider/bar/arc 提供 `value`/`min`/`max`；switch/checkbox 提供 `checked`；
dropdown/roller 提供 `selected`。场景的 `tree_assert.contains` 和
`tree_assert.absent` 对节点字段做超集匹配，分别要求至少存在一个匹配节点、
不存在任何匹配节点。

`sim.find` 接受与 `tree_assert` 相同的扁平字段子集：`type`、`text`、`app_id`、
`coords.x/y/w/h`、`flags.visible/hidden/clickable/scrollable/floating`、
`state.pressed/checked/focused/disabled`；数值可用 `{min,max}`。返回
`matches: [{layer, path, node}]`、`total` 和 `truncated`；空 query 会被拒绝，
确实需要全树时使用 `sim.tree`。`sim.inspect` 解析 `layer`（`screen`、`top`、`sys`、`bottom`）
和 `path`（子索引数组），返回受限子树；`depth:0` 只返回节点摘要。path 只在当前帧内
有效。

`sim.hit_test` 按显示输入顺序（`sys`、`top`、`screen`、`bottom`）返回最上层触摸目标及路径。
`sim.query_geometry` 返回 `{found, layer, path, geometry}`；`geometry` 包含绝对
`coords`、`content`、`click_area`、`scroll`、`ext_click_pad` 和
`overflow_visible`。参数可以是点，也可以是 `layer`/`path`。
场景中的 `assert_result` 可通过 `expect_fields` 指定 `geometry.click_area.w`
等点分路径。每个字段可以匹配精确值，或用 `min`、`max` 指定数值范围。

锁纪律：tree/screenshot/hash 持 `esp_lv_adapter_lock` 只读/拷贝；step/navigate 不持锁；
touch/key 只写原子态。`pause` 返回前完成 worker/flush 栅栏；暂停期间 `wait_idle`
不推进 tick。CI 会话驻留直到 `sim.exit` 或信号。

## 回归（sim/ci/run_ci.sh）

```sh
sim/ci/run_ci.sh                    # 端口预检 + check_lv_conf + 构建 + staged parity + 全部场景
sim/ci/run_ci.sh --scenario smoke_pages
                                    # 只跑一条场景；可重复传 --scenario
sim/ci/run_ci.sh --no-build --scenario smoke_pages
                                    # 复用已验证的 build/sim
sim/ci/run_ci.sh --no-build --jobs 4
                                    # 最多并行 4 条场景
SIM_PRODUCT=p4_reference sim/ci/run_ci.sh --scenario p4_smoke
                                    # P4 产品无关冒烟
sim/ci/run_ci.sh build/sim          # 构建自定义模拟器目录
```

`--log-dir DIR` 把每条场景的模拟器日志、JSON 报告和审查快照保存在 `DIR`
（默认 `build/agent/sim/<timestamp>-<pid>`）。构建使用 Ninja 静默模式，只省略进度行，
诊断信息仍会保留。`mt.py sim` 封装同一入口，只打印失败场景与日志目录。

快速循环选项：`--no-build` 复用已验证的 `build/sim`；`--jobs N` 最多并行 N 条场景；
`--keep-going` 在只读断言失败后继续诊断，遇到下一个有副作用的步骤前停止。默认仍是串行、遇错停止；使用 `--jobs` 时，
失败后不会再启动排队中的场景，但已运行的场景会完成。`mt.py sim --no-build` 会按 `SIM_PRODUCT`（默认 `mosaico_reference`）校验
`build/sim` 的缓存配置；需要复用非默认产品构建时显式设置该环境变量。

**场景截图是审查产物**：截图复制到 `$LOG_DIR/snapshots_<scenario>/`；
只有树和行为断言会令场景失败。`review_pages.py` 独立负责页面状态矩阵、几何 lint
和全页快照生成，不进行 PNG 基线比较。状态可用 `expect_absent` 断言错误成功提示或
旧目录行不存在；录音状态结合 `sim.sd svc` 的终态和目标路径列表校验同路径替换文件
仍在索引中。

**tree_assert 约定**：场景文本断言代表当前固件 UI 快照。GUI 调整期
`run_ci.sh` FAIL 是回归信号——有意改动在同一提交里更新场景断言；意外改动即
门禁生效。

**全页快照。** 页面滚动区延伸到屏幕下沿时，`review_pages.py` 使用 `sim.touch`
分段拖动，根据 `sim.tree` 中的 `scroll.top` 和 `scroll.bottom` 拼接完整页面。
快照宽度与面板相同，高度为视口高度加上可达的滚动距离。首屏保留页面顶部及随内容
滚动的标题。S3 面板为 368 × 448，P4 面板为 320 × 480，Mosaico 面板为 480 × 480。普通页面内嵌的列表，
以及在顶部时可滚动距离未超过拖动阈值（`MIN_REACHABLE_TRAVEL`）的页面，输出单帧截图。

审查器在合成后的系统层树中检查覆盖界面。控制中心这类内嵌且可滚动的覆盖层会在其
静态上下屏幕 chrome 之间拼接，生成高于视口的完整快照；没有可滚动内容页的全屏模态
界面仍输出单帧。面板的圆角边缘只保留在完整快照的真实顶部与底部：中间条带会丢弃
边缘带并由下一条带重绘对应行，因此不会出现横切控件行的拼接缝。lint 同样遍历系统层
覆盖界面，因此覆盖界面可见状态下的禁用控件和文本都会被检查。
`_walk_on_screen` 跳过隐藏子树，保留首屏下方需要滚动查看的行。快照、
`single_line` 和 `expect_visible` 都覆盖这些行。`expect_image` 和
`expect_absent_image` 在相同范围内分别检查指定语义图像 ID 是否出现和是否缺失。

`expect_rows` 在初始视口内逐组检查完整标签文字。每组文字都要出现在同一个
可见的 `lv_button` 中。例如 `"expect_rows": [["蓝牙", "未绑定"]]` 检查蓝牙行的状态。
`expect_modal` 检查最上层全屏模态界面内可见标签的完整文字。有模态界面时，两项检查均
忽略其后的页面。在 `seed` 步骤中执行 `tree_assert` 可以检查操作过程中的中间状态。

label 的显示规则直接读 `sim.tree` 的渲染结构（`long_mode`、`lines`），不看原始
字符串：`single_line` 要求 `len(lines) == 1`；WRAP 文本所需行高超过 `content_h + 2`
报 `clipped text`，行证据缺失或不完整时报 lint 错误。若 WRAP 标签的任一边缘在
实际横向或纵向滚动行程内始终无法显示，则报 `clipped by parent`。各边可以在不同滚动
位置显示，检查会考虑浮动子项和溢出绘制范围。文本以 `...` 结尾报 `truncated text`（状态可用 `allow_truncation`
前缀放行）；`balanced_prose` 命中的多行段落末行不得少于 3 簇，且不得以收尾标点
开行、以起首标点收行。

同一页面的各状态共享一个 sim 会话，`set_*` 状态会跨状态留存（例如 Wi-Fi 扫描
列表不会因切换到下一个状态而清空），因此每个状态都要自足：`home/root` 的控制
中心状态显式 `set_bluetooth {enabled:false}`，蓝牙磁贴才不依赖前序状态遗留的
 `bound` 值。宿主侧备忘录种子命令（`seed_notes`、`notes_block`、`notes_root_block`）
 写入模拟器数据根；请通过 `--data-dir PATH` 或 `SIM_DATA_DIR` 指定与当前会话一致的目录，
 `review_pages.py --no-launch` 连接外部模拟器时同样适用。

`mt.py ui --jobs 4 --save-trees` 最多并行审查四个页面。工具先根据生成的
`mt_product_profile.h` 筛选已编入的 App，再应用各产品的页面跳过规则和状态预期。
`review_pages.py` 的
`--jobs` 取值为 1 到 8，默认为 1。并行进程自动分配回环端口，各自使用独立存储，
按页面内的原顺序执行各状态。截图和控件树集中写入同一目录，报告按规格文件的
页面顺序合并。固定端口、`--no-launch`、`--data-dir` 和 `--keep-sim` 使用单进程模式。

`review_pages.py` 自己拉起 sim 时每个页面用独立进程（独立
 NVS 与 SD 目录），启动后重建文件夹具。否则一个以 `faulted`/`unmounted` 介质结尾
 的页面会被下一个页面继承，快照不再描述它自己的页面。代价是每页一次冷启动；
 `--no-launch` 驱动外部 sim 时保持单会话，不做此隔离；需要宿主侧备忘录种子时传入
 `--data-dir PATH`（或设置 `SIM_DATA_DIR`）。该模式还需标识被审查的
 二进制：传入 `--build-context PATH`（可以描述另一个 build），或让匹配的
`build-context.json` 位于所选 `--build` 目录；也可以从 `--build` 观察运行身份，
但不据此记录构建时的 Git 来源。若平台提供 `/proc/<pid>/exe`，工具会通过 `sim.ping` 的 pid 校验实时进程
二进制与清单中的 artifact hash；否则回退到实时 `sim.ping` 的
product/target/panel 身份核对。若清单声明了 `config_target`，实时值必须匹配；
旧模拟器未返回该值时，则必须通过实时进程的二进制哈希核验。外部 sim 必须以 `--ci` 启动，审查工具会在驱动
任何页面前先检查。审查工具启动的会话各自使用短临时目录存放 SD、NVS 和运行数据，
以适配 SD 挂载路径的 64 字节缓冲和天气缓存路径的 128 字节缓冲。
并行进程在截图目录保留失败页面的模拟器日志。
连接已有会话需显式传入 `--no-launch` 和 `--port`。

每个场景独立 sim 进程 + 独立 NVS 目录（resident-app 策略与冷启动一致）。
场景位于 `sim/ci/scenarios/`；`run_ci.sh` 遍历该目录，目录即唯一清单。覆盖内置
App、主页快捷方式与导航、计时器、天气、PM/滚动/录音生命周期、Flybirds、音乐、
充电、控制中心、存储，以及 agent 与验收契约。树断言为主门禁。

场景步骤支持 `by_product`：其浅层字段仅对匹配的模拟器产品覆盖当前步骤，产品专属
场景覆盖共用场景。

场景步骤 `weather_fixture` 的 `files` 字段将端点名映射到测试数据文件路径，
其中包含 `current`。运行器装好全部响应后连接 Wi-Fi，请求刷新，等待新一代数据
达到预期状态。`wait_weather` 检查当前数据，也适用于限流后保留缓存的场景。
两者的 `expect` 可取 `ready`（默认）、`degraded` 或 `rate_limited`，默认超时 10 秒。
`wait_pm` 推进 UI 的同时轮询 `sim.pm`，等到指定的 `pm_state`，默认超时 3 秒。
各等待步骤可用 `timeout_ms` 指定时限，受场景总时限约束。

`tap_image` 按十六进制 `semantic` ID 查找图标。`tap_text` 和 `long_press_text`
精确匹配文字。三者跳过隐藏或禁用的分支，找到可点击的祖先控件。目标被裁剪时，
运行器在所属视口内滚动。每次触摸前，运行器核对 `sim.hit_test` 返回的图层、
对象路径、控件类型和边界，确保点按命中目标，滚动从所属视口或其子控件起手。
设置 `include_layers: true` 后，先从前到后查找系统
覆盖层，再查找页面。标题与顶部控件默认参与搜索。`index` 按可见
匹配项从零计数，图标默认取第一项，文字默认取最后一项。`tree_assert` 的
`fullscreen: true` 配合 `contains` 校验当前面板的准确边界。
`center_x: true` 使用 `coords.w` 校验水平居中。`bottom_margin` 校验距底边的像素数，
根据 `contains` 里的 `coords.y` 或 `coords.h` 推导另一项。

`touch_guard.json` 检查慢速拖动、滑回原位和点按时的轻微抖动。
`control_center.json` 检查入口点按、取消、微调与快调。`all_apps.json` 覆盖 S3 的
待机确认。音乐场景覆盖播放三键及长列表翻页。
`python3 sim/tools/notes_restart_test.py --build build/sim` 使用所选构建验证重启后的备忘录持久化。

`flybirds.json` 的 `flybirds_restart_regression` 动作只通过实时树和触摸闭环得 1 分，随后验证重开 HUD 为 0、第二次零分结算与最高分 1；不设置种子或生产作弊入口。HUD/结算数值限定所属可见容器，隐藏祖先下的数字不参与断言。评分最多推进 360 个 33 ms 帧，每次结算最多等待 120 帧；RPC 错误、提前死亡或超时直接失败。场内触点避开系统左缘返回手势区，短 tap 不额外快进一秒；结算截图等待卡片淡入完成。

确定性依赖数据冻结：场景首步 `set_time/set_power/set_imu/set_wifi`，UI 稳定判据
为帧哈希连续两步不变 + `lv_anim_count_running()==0`。PNG 快照只保存、不参与基线比较。

TSan（WSL2 必须 `setarch -R`，同 app_core/tests/host/README.md）：

```sh
cmake -S sim -B build/sim-tsan -G Ninja -DSIM_SANITIZER=thread
cmake --build build/sim-tsan
setarch $(uname -m) -R build/sim-tsan/microtech_sim --headless --ci \
    --res-dir build/sim/sim_res_fs --nvs-dir /tmp/sim-tsan-nvs &
python3 sim/tools/run_scenarios.py sim/ci/scenarios/all_apps.json
```

## PM 策略与已知环境特性

- **默认超时**。`sim_runtime_boot` 在启动提交后选择常亮配置。`--ci` 冻结 LVGL
  时钟时，PM 仍按实际经过的时间运行。`sim.pm` 可设置熄屏和待机延迟。
- **触摸活动**。LVGL 工作线程消费新的按下或按住移动输入时，调用已注册的触摸中断回调。
  重复读取静止的按压点和未按下时移动指针都不会重置空闲计时。
- **熄屏与唤醒**。`pm_lifecycle.json` 验证短超时熄屏、黑帧和电源键唤醒。
- **WSL mirrored 网络**：boot 完成前连接 agent 端口会得到 SYN 静默超时而非
  RST-refused（mirrored 的 localhost 共享路由特性，非 sim 缺陷）；dev.py 已有
  60s 就绪等待，手工调试时先 `ss -tln | grep 5002` 确认监听。
- 退出方式：窗口关闭、`sim.exit` 和 SIGTERM 均设置退出标志；`dev.py` 另带 PID
  kill 兜底。

## 线程与像素模型

- LVGL worker 独占 `lv_timer_handler`，主线程泵 SDL，Agent 线程只走锁纪律表；
- 唯一像素路径：flush_cb → `custom_draw_bitmap` → `esp_lcd_panel_draw_bitmap`
  （sim_bsp blit 进面板尺寸的 RGB565 FB：S3 为 368×448，P4 为 320×480，Mosaico 为 480×480）→ 同步 `lv_display_flush_ready`；
- 宿主禁止 `lv_draw_sw_rgb565_swap`（真机 swap 仅服务 QSPI 面板端序）。

## 目录

`apps/` 入口；`bsp/` 模拟板；`runtime/` 装配；`ports/` shim 与服务 port；
`agent/` TCP 桥；`ci/` 检查与场景；`cmake/` 资源管线与链接脚本；`tools/`
simctl、场景运行器与审查工具；`stubs/` 平台桩与 CONFIG 镜像。
