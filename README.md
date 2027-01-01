**English** | [简体中文](README_ZH.md)

# MicroTech

MicroTech is ESP-IDF touchscreen firmware for Espressif ESP-Mosaico and
Waveshare ESP32-S3 and ESP32-P4 boards. Feed fish on the watch face, check
the forecast or use a local photo as wallpaper. The boards and the
[desktop simulator](sim/README.md) run the same LVGL pages. A
[product manifest](products/README.md) selects the board, screen layout and
apps for each build.

[Boards](#boards) · [Build](#build) · [Desktop simulator](#desktop-simulator) · [First boot](#first-boot) · [Source map](#source-map)

## Using MicroTech

The interface is in Simplified Chinese. The simulator screenshots below use
sample data. Select an image to see it at native resolution.

**S3** · Pixel Aquarium, Today’s Overview and Photo Clock

<p align="center">
  <a href="assets/readme/s3-aquarium.png"><img src="assets/readme/s3-aquarium.png" width="32%" alt="Pixel Aquarium with four fish below the clock"></a>
  <a href="assets/readme/s3-home.png"><img src="assets/readme/s3-home.png" width="32%" alt="Today’s Overview with a seconds ring and sunny weather"></a>
  <a href="assets/readme/s3-photo-clock.png"><img src="assets/readme/s3-photo-clock.png" width="32%" alt="Photo Clock with the built-in lighthouse wallpaper"></a>
</p>

**Choose a watch face.** The default on all three boards is “像素鱼缸” (Pixel Aquarium).
Tap the water to feed the fish. Long-press anywhere on the face to open
“主页风格”, swipe through the previews and tap “使用”. The board remembers
your choice after a restart. Swipe left on any face to see up to four favorite apps.

- On **“今日概览” (Today’s Overview)**, tap the time for Clock,
  the date for Calendar or the weather summary for current conditions.
  Tap “逐小时” for the [temperature curve and hourly chance of rain](assets/readme/s3-hourly.png).
  Pull down in Weather to refresh. The sky reflects local conditions and the
  time of day. The app labels cached and expired readings.
- **“照片时钟” (Photo Clock)** starts with a lighthouse illustration.
  Tap “选图” in the preview to choose a PNG or baseline JPEG directly inside
  `DCIM/` at the root of the media volume. Images must match the panel
  exactly (480×480 on Mosaico, 368×448 on S3, 320×480 on P4).
  The lighthouse returns while the image is unavailable.

**Gestures and buttons.** Swipe inward from either edge to go back. Click
AI on Mosaico or HOME on S3/P4 to return to the watch face. From there,
click again to open the app grid. Double-click for recent tasks. Long-press
AI on Mosaico or POWER on S3/P4 for “关机” or “重启”, then confirm.
On Mosaico, click BOOT to turn the screen off or wake it. The first AI
press after screen off only wakes the display. Customize both keys in
“系统设置” → “按键设置”. Hardware controls POWER. Holding BOOT at power-on
selects download recovery.

**P4** · Weather, Music and Control Center

<p align="center">
  <a href="assets/readme/p4-weather.png"><img src="assets/readme/p4-weather.png" width="32%" alt="Sunny sky behind the current temperature and hourly forecast"></a>
  <a href="assets/readme/p4-music.png"><img src="assets/readme/p4-music.png" width="32%" alt="Music player with synced lyrics and playback controls"></a>
  <a href="assets/readme/p4-recorder-card.png"><img src="assets/readme/p4-recorder-card.png" width="32%" alt="Control Center showing a six-second recording and a connected phone"></a>
</p>

**Record in the background.** With the media volume mounted, start a voice memo and
switch apps. Swipe down from the middle of the top edge to open Control Center.
The “语音备忘录” card shows elapsed time. Tap it to return to the
[recorder](assets/readme/p4-recorder.png).
Tap the button on the right to pause or resume. Tap the square on the left
to stop and save a WAV file.

**Brightness and volume.** Tap either value in Control Center to open a
dedicated adjustment screen. Use short drags for [fine control](assets/readme/p4-volume.png)
or longer drags for larger changes. Release inside the pad to apply the
change or outside to cancel. If the speaker is muted, it stays muted.

All three reference builds include a stopwatch, countdown and focus timers, notes
and to-dos with nine-key Pinyin input, a calculator, a file browser and
“飞鸟” (Flybirds). The timer picker and calculator keep unfinished edits
when the screen turns off.

## Boards

- [`mosaico_reference`](products/mosaico_reference/product.cmake) · Espressif ESP-Mosaico CoreBoard V1.0 / V1.2 (default)
- [`s3_reference`](products/s3_reference/product.cmake) · Waveshare ESP32-S3-Touch-AMOLED-1.8
- [`p4_reference`](products/p4_reference/product.cmake) · Waveshare ESP32-P4-WIFI6-Touch-LCD-3.5

| Item | ESP32-S31 · Mosaico | ESP32-S3 | ESP32-P4 |
| --- | --- | --- | --- |
| Panel | 480×480 AMOLED | 368×448 AMOLED | 320×480 IPS LCD |
| Bluetooth | Bluedroid · BLE, A2DP Source, AVRCP Target | NimBLE · BLE | NimBLE · BLE |
| Wi-Fi | Built in | Built in | ESP32-C6 over SDIO |
| Audio | ES8311 | ES8311 | ES8311 |
| Files | 128 MB SPI NAND | SPI SD | SDMMC |
| Idle power modes | Screen off, connected light sleep and offline deep sleep | Screen off and CPU standby | Screen off |
| Camera | Optional OV3640 or SC101IOT on left H2 | — | Optional OV5647 |
| IMU / external RTC | Yes / No | Yes / Yes | No / No |
| Compass | Two BMM150 magnetometers | — | — |

Mosaico and S3 include a [bubble level](assets/readme/s3-level.png)
using the onboard IMU. Mosaico selects the CoreBoard pin map at boot.
Camera saves a PNG in the mounted volume's `DCIM/` folder, 480×480 on
Mosaico NAND and 320×480 on P4 SD. All three products can browse this
folder in “相册”.

**Mosaico standby.** After the standby delay, an idle authenticated BLE
connection or reconnect advertisement allows automatic light sleep. The
display runs at full CPU frequency. Idle Wi-Fi can pause until a request
needs it or the screen wakes. A phone transfer can keep using BLE while
Wi-Fi stays paused. An active Wi-Fi connection with unsaved credentials
or an active USB host blocks timed standby. An open serial console with
DTR asserted also blocks manual standby. If you connect USB during standby,
wake the display to let the host enumerate the serial port.

With standby enabled and Bluetooth off or the phone unpaired, Mosaico
can enter deep sleep after 30 continuous minutes of screen-off time.
Active work and unsaved drafts after a Notes write failure defer deep
sleep. A running or paused countdown, focus session or stopwatch also
delays entry. After a failed deep sleep attempt, the minimum retry
delay increases from 30 seconds to 2 minutes and then 10 minutes. Waking
the display resets the delay. AI or an enabled wrist raise starts the
firmware again after deep sleep. BOOT can wake the display from light sleep.

On Mosaico, either key or a wrist raise can wake the display. “显示与电源”
controls wrist wake and face-down screen-off. “声音与触感” controls vibration
and its intensity. Countdown and focus alerts can vibrate with the screen
off.

On S3, the CPU stays awake for reconnection while Bluetooth is on and a
phone is paired. Both boards keep the pairing when Bluetooth is turned off
and support shutdown or restart with the phone connected.

**Check the P4 chip revision before building.** The
[P4 defaults](sdkconfig.defaults.esp32p4) target ESP32-P4 revision **1.x**.
Wi-Fi and BLE require compatible [firmware for the onboard ESP32-C6](firmware/c6-cp/README.md).
The C6 has its own build and flash procedure. Local apps still work offline
if the ESP-Hosted link fails to start.

## Build

Start in a shell with ESP-IDF 6.1.1 activated, CMake 3.22 or newer and Ninja.
The [S31](dependencies.lock.esp32s31), [S3](dependencies.lock.esp32s3)
and [P4](dependencies.lock.esp32p4) locks select LVGL 9.6.1.

```sh
git clone --recurse-submodules https://github.com/MingYuan0415/MicroTech.git
cd MicroTech
python -m pip install -r requirements-asset-pipeline.txt
```

For an existing checkout, run `git submodule update --init --recursive` from
the repository root, then run the Python install command above.

A fresh build defaults to Mosaico. In an existing checkout, select
`esp32s31` explicitly to switch from another board. For the Waveshare boards
use `esp32s3` or `esp32p4`. Changing targets replaces the local `sdkconfig`,
so save private settings first.

```sh
idf.py set-target esp32s31
python3 tools/agent/mt.py build idf
```

The first build prepares the managed components and `build/config/sdkconfig.h`
used by the simulator. You can do this without connecting a board.

**Build the three reference products in parallel.** To check all boards with
repository defaults, use the [build wrapper](doc/agent-workflow.md). It keeps
each build in `.cache/agent/firmware/<product>/` and leaves the root
`sdkconfig` and `build/` intact. The flash command below uses the root build.

```sh
python3 tools/agent/mt.py build idf --products mosaico_reference,s3_reference,p4_reference --jobs 3
```

**Theme font.** The firmware and simulator use [MTFont](libs/mtfont/README.md)
and the [MicroTech Sans SC pack](layers/app_manager/app_theme/README.md).
Both require MTF2. The bundled pack uses fitted Han outlines. Devices
with an earlier MTF2 pack can keep it. For a font-only update, use the
`res` image matching the product and its resource layout. The font
occupies space in `res`, separate from the app image.
A recursive checkout includes both. Normal builds need no font conversion.
The project applies `sdkconfig.mtfont.defaults` after the board defaults.
When migrating an existing configuration, disable
`ESP_LVGL_ADAPTER_ENABLE_FREETYPE` and `LV_USE_FREETYPE` in
`idf.py menuconfig` if they are still enabled. Flash the app and `res`
images from the same build when migrating from TTF or MTF1 resources.

## Desktop simulator

After the first build, install the [host dependencies](sim/README.md#prerequisites-wsl2--debian--ubuntu).
The simulator uses the selected product's panel dimensions.

**Capture a watch face.** This command captures the default aquarium and
prints the screenshot directory. Replace `aquarium` with `current_weather`
for an overview with sample weather or `photo_clock` for the lighthouse. These
[sample states](sim/ci/review/spec.json) work without a display or a weather
service account.

```sh
python3 tools/agent/mt.py ui --pages home/root --state aquarium
```

**Try the controls.** In a graphical session, start the simulator with the
simulated music backend.

```sh
SIM_MUSIC_BACKEND=fake python3 sim/dev.py
```

Choose `1` to launch, `1` for `home`, then `2` for offline mode. Click and drag
to simulate touch. **F1** and **F2** act as AI and BOOT on Mosaico. On S3 and P4,
**F1** and **F2** act as HOME and POWER. This session starts
without the sample forecast. Choose `0` in the terminal to stop the simulator.

## First boot

### ESP-Mosaico

Use a USB data cable to connect the CoreBoard Type-C port directly.
A running MicroTech CDC console can enter the ROM downloader automatically.
For a factory board with an unrecognized console, or if the application
cannot start, turn the board off. Hold BOOT, press POWER to turn it on
and release BOOT once the ROM port appears. See the official
[V1.2](https://docs.espressif.com/projects/esp-dev-kits/zh_CN/latest/esp32s31/esp-mosaico/user_guide.html)
and [V1.0](https://docs.espressif.com/projects/esp-dev-kits/zh_CN/latest/esp32s31/esp-mosaico/user_guide_v1.0.html)
guides. Use the port assigned on your system.

```sh
python3 tools/agent/mt.py device status --port /dev/ttyACM0 --probe
```

**Updating a Mosaico running the NimBLE build.** Back up your local
`sdkconfig`, regenerate it from the S31 defaults and reapply your service
settings. Flash the partition table, app and resources together on the first update.
The [Mosaico layout](partitions_16m_mosaico.csv) allocates 5 MiB for the app
and 9 MiB for resources, with NVS and user data at their existing offsets.

```sh
python3 tools/agent/mt.py device flash --port /dev/ttyACM0 --yes --monitor
```

If the board was paired, the first Bluetooth start retires its old phone
binding. Forget MT in the phone’s Bluetooth settings and pair again.

**Installing MicroTech over the factory system.** The following command
replaces the entire 16 MiB NOR, including the factory firmware, settings and
data partitions.

```sh
python3 tools/agent/mt.py device flash --port /dev/ttyACM0 --yes --initialize-nor --monitor
```

For normal updates omit `--initialize-nor`. The wrapper follows the same USB
serial number as the device changes from ROM to application CDC. WSL may
need USB forwarding and read/write access restored on the new port. If
writing succeeded but boot verification failed, check the monitor log.
Use `python3 tools/agent/mt.py device smoke --port /dev/ttyACM0` on the
running console to check a fresh software restart.

**NAND is separate.** Camera, Files, Album and Recorder use a private MicroTech
volume at `/media`. The board leaves unrecognized NAND contents untouched.
To create the volume, open “系统设置” → “设备状态” → “存储管理” →
“初始化内置存储”. Confirm “清除并初始化” only if you intend to erase the
entire NAND, including factory files and photos. Keep power connected.

**Optional camera.** Power off before fitting the
[ESP-Mosaico camera module](https://docs.espressif.com/projects/esp-dev-kits/zh_CN/latest/esp32s31/esp-mosaico/user_guide_camera.html)
to the left H2 connector with the lens above the flash. Both CoreBoard
versions accept camera PCB V1.2
(OV3640) or V1.4 (SC101IOT). Power on and open “相机”. Preview works
without a mounted volume. Mount the MicroTech volume to enable the
shutter. “补光 开” lights a single shot and “镜像 开” mirrors the preview
and the saved PNG. Tap the last shot at bottom left to open it in “相册”.

Recorder requires at least 8 MiB free. It sets aside 64 KiB for metadata
when calculating the available time and saves the WAV at the displayed
limit, up to 30 minutes per recording.

**Compass.** Open “指南针” in the app grid and tap “开始校准”. Move away
from magnets and metal. Slowly turn the board so the screen, back and each
of the four edges face up in turn. Follow the prompts until the dial appears.
The red tip points to magnetic north. The number is the clockwise bearing
of the top edge, with no correction for magnetic declination. If the board
is too steep or the field is disturbed, the bearing disappears until the
readings recover. Tap “校准” to repeat the process. Calibration survives
restarts and is cleared by a factory reset.

To view both magnetometers and test vibration, open “系统设置” → “关于与维护”
and tap “MicroTech” five times. V1.0 also offers a status LED test.

### Waveshare S3 and P4

Run this from the project root to flash firmware and resources and open the
serial monitor. Press `Ctrl+]` to exit.

```sh
idf.py flash monitor
```

### Setup wizard

On the “欢迎使用 MicroTech” screen, choose “在设备上配网” to enter Wi-Fi
credentials on the board or “手机配网” to use a phone over BLE. Once Wi-Fi
connects, tap “进入主页”. To start offline, choose “稍后设置”. You can reopen
the wizard from “系统设置” → “连接向导”.

### Connect a phone

Use a [Device Link](https://github.com/MingYuan0415/mt-device-link-contract/blob/main/README.md)
client. Start pairing from “手机配网” in the wizard or “系统设置” → “蓝牙” →
“配对手机”. Check that the [six-digit code](assets/readme/p4-pairing.png)
matches on both screens before confirming.
In the wizard, wait for “用手机为设备连接 Wi-Fi” before sending the credentials
and starting the connection from the phone.

When a paired phone reconnects, Bluetooth settings and Control Center show
“正在验证” during authentication, “正在恢复” during automatic recovery and
“已连接” once authenticated. Clients that support file transfers can upload
and download files on the media volume. With wallpaper support, a client can also apply
a photo to “照片时钟” or restore the lighthouse.

### Connect Bluetooth headphones on Mosaico

Enable Bluetooth, put the headphones in pairing mode and select them under
“系统设置” → “蓝牙” → “蓝牙耳机”. Mosaico sends music to one headset and
keeps the BLE phone connection available. It remembers the last five headsets.
Select one manually after a restart. Leaving this page stops discovery.

If the headset disconnects, music pauses. Resume manually on the connected
headset or the onboard speaker. Playback, track and volume controls are
available on compatible headphones. Recording and games use onboard audio.

### Optional online services

Weather and Music prefer Wi-Fi. If Wi-Fi disconnects or transfers repeatedly
fail, new requests can use a paired phone with network sharing enabled and
authorized. Check “系统设置” → “设备状态” → “联网方式” for the
[current route](assets/readme/p4-phone-route.png).

- **Live weather.** Run `idf.py menuconfig` and open `MicroTech product integration`.
  Set `Weather server base URL` to the HTTPS origin of your `mt-server`
  instance, without a path, query or fragment. Set `Weather device token`
  to the token it issued, without the `Bearer` prefix. Rebuild and flash.
  If either field is empty, Weather shows “服务未配置” (service not configured).
  The token is stored in plaintext in `sdkconfig` and compiled into the firmware.
- **QQ Music.** Once online, open “音乐”, choose a sign-in method and scan
  the QR code. You can browse playlists, edit the queue and follow synced lyrics.

## Source map

The [architecture diagram](assets/readme/architecture.svg) shows how apps
and services connect to the board or simulator. App Manager handles
navigation and page lifecycles. The watch face and Weather share a forecast
from `weather_service`. A separate `recorder_service` keeps writing audio
to the media volume when you switch apps.

Each build packages the selected fonts and images in `res`. Notes use the
separate `data` partition on [Mosaico](partitions_16m_mosaico.csv) and
[S3/P4](partitions_16m_single_app_res_data.csv).
For a compact example, see [`minimal`](products/minimal/product.cmake).
This S3 test product includes only Home, Menu and Settings, with the radio
disabled.

| Task | Start here |
| --- | --- |
| Follow startup and service initialization | [Firmware entry](main/app_main.c) and [runtime](main/app_runtime.c) |
| Choose apps and resources | [Products](products/README.md) and [built-in apps](https://github.com/MingYuan0415/apps/blob/main/README.md) |
| Trace navigation, screen wake and Control Center | [App Manager](https://github.com/MingYuan0415/app_manager/blob/main/README.md) and [service bridge](main/app_runtime_control.c) |
| Check P4 display settings | [App Manager defaults](https://github.com/MingYuan0415/app_manager/blob/main/app_core/Kconfig) for 48-row draw buffers and PPA blending, plus the [SPI queue capacity test](tests/configuration/test_product_catalog.py) |
| Follow audio, networking, storage and sensors | [Middleware](https://github.com/MingYuan0415/middleware/blob/main/README.md) and [board support](https://github.com/MingYuan0415/bsp/blob/main/README.md) |
| Reproduce a page or interaction | [Simulator guide](sim/README.md), [page states](sim/ci/review/spec.json) and [scenarios](sim/ci/scenarios/) |

Prefer PSRAM for buffers and task stacks that can safely use it. This leaves
contiguous internal SRAM available for display and audio DMA. See
[memory placement](doc/code-style.md#9-firmware-memory-placement) and
[checking DMA headroom under load](doc/verification.md#internal-sram-and-dma-headroom).

See the [development guide](AGENTS.md) and [verification guide](doc/verification.md)
for build and test workflows. The simulator exercises layout and interaction.
Radio behavior, audio quality, display timing and power consumption need
hardware checks.

## License

MicroTech is a personal project under the [MIT License](LICENSE), with no
warranty or commitment to maintenance or support.
