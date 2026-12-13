# 中间件审查报告（2026-12-13）

## 已修复的问题

本轮修改了 10 个生产组件。按根因归类，未发现已证实的 `blocker`（阻止构建、启动或必然造成不可恢复损失）；修复 7 组 `major`（功能、并发或资源生命周期错误）和 5 组 `minor`（边界行为、效率和测试可靠性）。级别针对修复前的实现，不把推测的硬件后果算作复现。

下表源码相对 `layers/middleware/components/`，测试证据编号对应 `.cache/agent/logs/20261213-<编号>-test-<套件>-<配置>.xml`。左侧为复现，右侧为修复后通过。旧日志中的行号以当时源码为准。

| 级别 | 触发、影响与依据 | 修复位置和验证 |
| --- | --- | --- |
| major M1 | 录音初次索引未标忙，后续刷新出队清除请求标志后才标记扫描。`main/app_runtime_pm.c:107` 和 `:329` 可在这段时间误判为空闲。 | `recorder_service/src/recorder_service.c:813`、`:1569`：初次投递前标忙，同一锁内交接请求与扫描状态，扫描结束才释放；仍允许扫描期间排入后续刷新。队列出队、读取元数据及完成后的断言：`160742-749843 → 161401-280266`。未在真机复现休眠期间的 SD 故障。 |
| major M2 | RTC 首次状态读取瞬时失败，工作线程可能无限等待，已启用的闹钟不再上报。 | `time_service/src/time_service.c:386`、`:503`、`:695`：失败后按 1 秒周期唤醒恢复，和外部配置串行；成功后按启用状态恢复监控，待投递事件仍能重试。注入首次超时，随后验证挂起闹钟事件：`155553-559154 → 155715-593629`。 |
| major M3 | 已连接时取消或超时会消耗驱动扫描号；仅在成功完成时推进预期号导致后续结果被丢弃。主机和模拟器还会跳过编号 0。 | `wifi_service/src/wifi_service_worker_ops.c:1088`、`:1216`：学习首个编号后，在每次成功启动时推进；跨零时兼容 0 和跳零序列，匹配后重新同步。`tests/connectivity/test_wifi_cycle.c:567` 覆盖取消、超时、迟到的 255、有效的 1、保持连接且不重启射频。`160412-646525`、`161957-759526 → 162139-296956`。 |
| major M4 | 删除当前连接的单个网络后策略已关闭，但断开操作会重新启动无线执行器，物理状态仍为 `STARTED`。 | `connectivity_manager/src/connectivity_manager.c:3320`：持久化成功后停止活动链路或最后一个配置对应的射频，取消旧连接周期；停机失败报告 `RADIO_UNAVAILABLE`，不伪造存储回滚。删除未用网络仍保留连接。`tests/connectivity/test_wifi_cycle.c:509`，`160250-969049 → 162139-296956`。 |
| major M5 | 音乐流任务用 `xTaskCreatePinnedToCoreWithCaps` 创建，却用普通 `vTaskDelete` 自删。IDF 将其栈与任务控制块按静态内存处理，普通删除不回收。 | `music_service/src/music_stream.c:770`、`:851`：配对 `vTaskDeleteWithCaps(NULL)`。依据 `$IDF_PATH/components/freertos/esp_additions/idf_additions.c:152`。S3 配置每个流任务栈 20,480 B，另有控制块；风险按任务销毁次数计，不按曲目数计。固件编译通过，主机和模拟器均不执行该设备流任务，未实测堆回收。 |
| major M6 | UI 投递成功后在锁外累加 `ui_batches`，和 `event_bus_get_stats` 存在数据竞争。 | `event_bus/src/event_bus.c:633`：统计和批次提交共用锁，无同步订阅者时跳过重复扫描。并发统计读取与发布的 TSan 复现：`155125-083778 → 155217-965059`。 |
| major M7 | 倒计时和专注每次快照丢弃亚毫秒余量；每 600 微秒读一次能让倒计时停止推进。秒表单段达到约 49.7 天后不再增长。 | `timer_service/src/timer_service.c:60`：按已消费的整毫秒推进起点，64 位经过时间与专注周期计算，仅在写回 32 位计数时限幅。覆盖 5 × 600 微秒、4 × 1,250 微秒、长秒表和计数极限：`155037-442525 → 161401-022387`。 |
| minor m1 | Device Link 的 32 位截止时间恰好回绕为 0 时被视为未设置，操作可能永不超时。 | `device_link/src/device_link_v1_engine.c:377`：将是否启用与截止值分开。验证 0 前剩余 1 毫秒、到点只完成一次，不改变线协议。`155331-525713 → 155411-412850`。 |
| minor m2 | 文件服务空闲时每 50 毫秒唤醒；目录枚举与翻页探测重复，子项在 `readdir` 与 `stat` 之间消失导致整页失败。 | `file_service/src/file_service.c:375`、`:736`：统一枚举和向前探测，只跳过子项 `ENOENT`，保留目录自身错误、I/O 错误及版本失效检查。空闲无限等待，关闭时显式唤醒。队列超时参数、真实删除子项和分页：`155553-559146`、`160743-824755 → 160945-346561`。 |
| minor m3 | IMU 读取和发布后再等待整个采样周期，处理时间累加到每次采样间隔。 | `imu_service/src/imu_service.c:435`：正常路径扣除本轮耗时，超期至少让出 1 个节拍。100 Hz、1,000 Hz 系统节拍下模拟跨回绕耗时 3 个节拍，剩余等待 7 个。`155911-741971 → 160130-972959`。不是硬实时或实测采样率承诺。 |
| minor m4 | 仅因非零初值的代数计数器，整个 Wi-Fi 共享对象进入 `.data`。 | `wifi_service/src/wifi_service.c:32`：保留原子递增及初值，将计数器单独存放，其余 6,272 B 进入 `.bss`。链接对比见下文。 |
| minor m5 | 录音部分写测试依赖固定延时，故障计数器并发写入；连接套件的消毒器选项原先仅覆盖一个可执行文件。 | `recorder_service/tests/host/recorder_service_stream_test.c:534` 用已有条件变量逐次确认写入，修复测试数据竞争，`161034-085052 → 161413-104201`。`tests/connectivity/CMakeLists.txt:128` 为三个程序共享消毒器选项，`162153-135933`。 |

## 审查范围与资源

主仓库基线 `cbfbfcf`，中间件基线 `025a61f1b55679615d11a9ae3f3b77345d03a1c3`，验证对象为上述基线加本轮改动。按入口、退出、资源所有权、并发交接、超时及错误传播追踪组件和 `main/app_runtime.c`、`main/app_runtime_pm.c`、应用侧消费者与主机替身。三组只读辅助审查分别覆盖网络、存储音频、电源时间；只把能从调用链或实验核实的结论列为修复。此处的覆盖不意味着穷举每条路径。

表中数值来自 `s3_reference` 最终链接映射，按组件同名归档的符号求和，单位为字节。列为 Flash 加载量、内部静态 RAM 和静态 PSRAM；不含独立依赖库、堆、运行时栈或硬件缓冲，不能相加当作设备峰值。测试列为主机用例数，两个网络组件共用同一个套件。

| 组件 | 主要审查路径 | 测试 | Flash | 内部 RAM | PSRAM |
| --- | --- | ---: | ---: | ---: | ---: |
| `audio_service` | 独占租约、停止补偿、I/O 排空、音量持久化 | 1 | 3028 | 108 | 0 |
| `ble_runtime` | NimBLE 生命周期、异步身份、发送调度、超时 | 28 | 52442 | 8512 | 0 |
| `chore_service` | 固定槽、协作取消、暂停后周期任务、参数回收 | 1 | 3557 | 336 | 0 |
| `connectivity_manager` | 连接周期、保存与删除、策略和射频状态，M4 | 共用 3 | 23855 | 14601 | 0 |
| `device_link` | 编解码、操作关联、截止时间，m1 | 2 | 4821 | 0 | 0 |
| `device_link_service` | 绑定窗口、确认、终态与恢复出厂启动门控 | 3 | 14565 | 7454 | 0 |
| `event_bus` | 订阅时序、批次、统计和同步投递，M6 | 1 | 5701 | 1139 | 2560 |
| `factory_reset_service` | 重置日志、恢复执行和 API 生命周期 | 1 | 1051 | 14 | 0 |
| `file_service` | 排队、取消、游标、介质版本及退出，m2 | 1 | 7253 | 2136 | 0 |
| `imu_service` | 周期、中断重试、暂停与停止，m3 | 4 | 4034 | 205 | 0 |
| `mt_log` | 日志宏、初始化及主程序接入 | 无独立套件 | 7 | 0 | 0 |
| `music_service` | 队列、缓存、快照、流任务和音频租约，M5 | 6 | 51273 | 113 | 31176 |
| `nv_storage` | 初始化、读写提交、错误传播和释放 | 1 | 1585 | 674 | 0 |
| `onboarding_service` | 缺失或无效存储值、写成功后发布状态 | 无独立套件 | 389 | 5 | 0 |
| `power_service` | PMU 无效快照、充电桥与中断 | 1 | 3145 | 100 | 0 |
| `recorder_service` | 录音收尾、扫描、忙状态和音频测试，M1、m5 | 5 | 11902 | 1229 | 7168 |
| `sd_storage_service` | 挂载代数、共享修订号、三类租约与故障恢复 | 1 | 2866 | 234 | 0 |
| `system_pm` | 待机准备、提交复核、撤销和唤醒回滚 | 1 | 3497 | 131 | 0 |
| `time_service` | RTC、闹钟、SNTP 与网络状态同步，M2 | 5 | 8522 | 315 | 0 |
| `timer_service` | 单调时钟、快照与完成回调，M7 | 1 | 2405 | 233 | 0 |
| `weather_service` | 定位、分数据集退避、手动刷新和快照有效期 | 4 | 36120 | 1250 | 0 |
| `wifi_service` | 扫描所有权、取消、超时和事件相关性，M3、m4 | 共用 3 | 17677 | 6325 | 0 |
| 合计 | 22 个组件 | 70 | 259695 | 45114 | 40904 |

同一 IDF v6.1、同一 S3 产品、配置摘要均为 `fd13dae63d38970aad2092ed9fd3670050c00b0956df684654ade513ca04dacd`。基线 `/tmp/mt-audit-VLTrGhD2/build`，最终 `build`。镜像从 3,066,672 B 降至 3,060,112 B，净减 6,560 B。`.data` 减少 6,272 B，`.bss` 等量增加，`.text` 减少 288 B，静态 RAM 和 PSRAM 总量不变。文件服务目标文件减少 498 B，录音减少 215 B，连接管理增加 138 B，扫描操作增加 51 B。应用分区用量 72.96%，资源分区 79.33%，资源镜像未变。

`connectivity_manager` 的 `s_manager` 占内部 RAM 14,592 B，`device_link_service` 的 `s_service` 占 6,864 B。进一步压缩应先测队列峰值和终态积压，再决定是否调整容量。文件服务消除了原先每秒约 20 次定时等待到期，未把理论唤醒次数换算为电流。大目录浏览仍分两遍读取，录音库仍遍历目录并检查 WAV 文件，建议用实际 SD 卡记录首屏、翻页和退场延迟的分位数。

## 剩余风险与取舍

1. **major，真机优先**：主机端口与 `sim/ports/fakes/sim_wifi_port.c:488` 均按成功启动递增并跳过 0；IDF 仅提供完成事件的编号，未承诺不同驱动在取消后的递增规则。首次学习前的迟到事件、回绕附近连续取消和丢包仍需 S3 原生及 P4 托管 Wi-Fi 实测。验证时记录扫描号、终态、链路连续性和关闭后的射频状态。
2. **major，真机优先**：M5 需要重复创建、播放、销毁并观察空闲任务回收后的 PSRAM、内部堆和最大连续块；M1 需在索引刷新、录音收尾和大目录读取期间请求待机。无实测的 DMA、SPI、RTC 引脚、射频、电流、堆峰值和栈余量结论。
3. **minor，需策略确认**：`recorder_service/src/recorder_service.c:556` 将 `ENOTDIR` 与 `ENOENT` 同视为空库，符合 `recorder_service/README.md:175`。普通文件占用录音路径时可能误导用户。应先约定可显示的目录冲突错误，再一起修改扫描、启动和页面状态，避免只让页面永久等待。
4. **minor，保留已有契约**：`main/app_runtime.c:223` 丢弃无效 PMU 快照，`main/tests/host/app_runtime_test.c:1589` 验证这一行为。持续故障可能留下陈旧充电信息，不宜把读取失败当作拔电。`system_pm/src/system_pm.c:402` 的取消等待有界，但准备与回滚耗时之和可能更长；应测慢参与者的最终恢复状态。
5. **未认定为缺陷**：`connectivity_manager/src/connectivity_manager.c:1928` 明确保留已联网但未持久化的临时目标，存储失败不等于网络断开。`weather_service/src/weather_service.c:1963` 的分数据集重试也不等于 `:2555` 的手动刷新限制；直接把后台退避显示为用户等待时间会误导 `layers/apps/weather_app/src/weather_root_page.c:640` 的提示，未改语义。
6. **minor，测试维护**：`tests/connectivity/test_connectivity_pipeline.c:3169` 的入口未执行 13 个旧的静态测试函数，例如 `:2170`、`:2688`、`:2992`。`tests/connectivity/CMakeLists.txt:67` 关闭未使用函数告警。建议先按当前扫描优先策略迁移仍有效的断言，删除与 `wifi_cycle` 重复的过时流程。本次新增用例均实际执行，旧函数不计入覆盖。`mt_log`、`onboarding_service` 无独立主机套件；模拟器链接真实实现，`tests/integration/CMakeLists.txt:55` 使用引导替身，尤其缺少引导写入失败重试测试。
7. **minor，工程维护**：`ble_runtime/src/ble_nimble_port.c`、`connectivity_manager/src/connectivity_manager.c`、`music_service/src/music_service.c` 均超过 4,000 行。后续宜按事件身份与调度、策略与持久化、目录与播放队列的所有权边界拆分，先固定行为测试，不单凭行数调整。

## 验证与证据索引

- 主机：`python3 tools/agent/mt.py test <套件>`，18 个组件套件 67 项、`connectivity` 3 项、`main` 13 项、`integration` 2 项，合计 21 套件 85 项，不重复计算消毒器和重跑。主机套件名由组件名的下划线换为短横线；`wifi_service` 与 `connectivity_manager` 使用 `connectivity`。
- TSan：`--profile thread`，`event-bus`、`time-service`、`imu-service`、`file-service`、`recorder-service`、`connectivity` 共 19 项。录音用 `setarch x86_64 -R python3 tools/agent/mt.py test recorder-service --profile thread --repeat until-fail:3` 避开本机 TSan 地址映射冲突，连续三轮通过。音乐 `--profile address` 6 项。原始结果在 `.cache/agent/logs/` 下的 JUnit 文件；原始日志会轮转。
- 格式：`python3 tools/agent/mt.py fmt --check` 检查 27 个文件；主仓库和 `layers/middleware` 的 `git diff --check` 均通过。
- 固件：下表各工作目录运行 `python3 tools/agent/mt.py build idf`，均零警告。各目录下 `build/build-context.json` 记录目标、产品和产物，日志在各自的 `.cache/agent/logs/`。隔离目录只同步工作树中的已跟踪文件，未复制 Git 元数据，故 `git_head` 为 `unknown`；构建后对已跟踪文件进行校验和比对，均无差异。

| 产品与目标 | 工作目录 | 应用镜像（B） | 构建日志 |
| --- | --- | ---: | --- |
| `s3_reference` / `esp32s3` | 仓库根目录 | 3060112 | `20261213-162139-175707-build-idf.log` |
| `p4_reference` / `esp32p4` | `/tmp/mt-audit-VLTrGhD2/p4` | 3218064 | `20261213-162152-793921-build-idf.log` |
| `minimal` / `esp32s3` | `/tmp/mt-audit-VLTrGhD2/minimal` | 2913312 | `20261213-162152-793945-build-idf.log` |

- 体积：`python3 .agents/skills/codesize/codesize.py compare-builds --before /tmp/mt-audit-VLTrGhD2/build --after build --object-diff`；`analyze-current --build-dir build --format csv` 按组件归档汇总；`package-size --before /tmp/mt-audit-VLTrGhD2/build --after build` 核对镜像及余量。临时基线和隔离工作区在本机 `/tmp`，不属于版本库。
- 模拟器：`python3 tools/agent/mt.py build sim` 通过 `s3-fake`、`s3-real`、`p4-fake`、`minimal-fake`，见 `build/sim-gate/build-context.json`。模拟器 P4 使用 P4 面板和 S3 配置镜像，不等同于 P4 固件验证。即使选择真实音乐服务，`sim/CMakeLists.txt:347` 也以模拟流取代设备解码任务。
- 场景：`python3 tools/agent/mt.py sim --jobs 6 --keep-going` 在 `s3_reference` 通过 38/38，包含 `home_timer`、`storage_files`、`recorder_playback_pm` 和 `music_play_pause_flow`，证据 `.cache/agent/logs/20261213-162214-256855-sim/`。`SIM_PRODUCT=minimal python3 tools/agent/mt.py sim --scenario offline_boot` 通过 1/1，证据 `.cache/agent/logs/20261213-162501-914473-sim/`。合计 39 个不同场景；P4 仅做构建验证。
- 本轮未推送、未烧录、未擦除，未改变产品配置或依赖锁。中间件子模块提交 `69f4af1` 包含生产改动和组件回归测试；主仓库包含对应的子模块指针、连接测试和本报告。
