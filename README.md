**English** | [简体中文](README_ZH.md)

# MicroTech

MicroTech is ESP-IDF firmware for two Waveshare touchscreen boards based on
the ESP32-S3 and ESP32-P4. You can feed fish on the watch face, check the
forecast or use a photo from your SD card as wallpaper. The boards and the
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

**Choose a watch face.** The default on both boards is “像素鱼缸” (Pixel Aquarium).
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
  `DCIM/` at the root of the SD card. The image must match the panel exactly
  (368×448 on S3, 320×480 on P4). If the card is removed, the lighthouse
  returns until the card is mounted again and the image is available.

**Gestures and buttons.** Swipe inward from either edge to go back. By default, HOME
opens the app grid from the watch face and returns to the watch face from an
app. Double-press HOME for recent tasks. Hold POWER and confirm “关机” to
shut down or “重启” to restart. In “系统设置” → “按键设置”, you can
assign actions to single, double and long presses of HOME and POWER.

**P4** · Weather, Music and Control Center

<p align="center">
  <a href="assets/readme/p4-weather.png"><img src="assets/readme/p4-weather.png" width="32%" alt="Sunny sky behind the current temperature and hourly forecast"></a>
  <a href="assets/readme/p4-music.png"><img src="assets/readme/p4-music.png" width="32%" alt="Music player with synced lyrics and playback controls"></a>
  <a href="assets/readme/p4-recorder-card.png"><img src="assets/readme/p4-recorder-card.png" width="32%" alt="Control Center showing a six-second recording and a connected phone"></a>
</p>

**Record in the background.** With an SD card mounted, start a voice memo and
switch apps. Swipe down from the middle of the top edge to open Control Center.
The “语音备忘录” card shows elapsed time. Tap it to return to the
[recorder](assets/readme/p4-recorder.png).
Tap the button on the right to pause or resume. Tap the square on the left
to stop and save a WAV file.

**Brightness and volume.** Tap either value in Control Center to open a
dedicated adjustment screen. Use short drags for [fine control](assets/readme/p4-volume.png)
or longer drags for larger changes. Release inside the pad to apply the
change or outside to cancel. If the speaker is muted, it stays muted.

Both reference builds include a stopwatch, countdown and focus timers, notes
and to-dos with nine-key Pinyin input, a calculator, an SD file browser and
“飞鸟” (Flybirds). The timer picker and calculator keep unfinished edits
when the screen turns off.

## Boards

- [`s3_reference`](products/s3_reference/product.cmake) · Waveshare ESP32-S3-Touch-AMOLED-1.8
- [`p4_reference`](products/p4_reference/product.cmake) · Waveshare ESP32-P4-WIFI6-Touch-LCD-3.5

| Item | ESP32-S3 | ESP32-P4 |
| --- | --- | --- |
| Panel | 368×448 AMOLED | 320×480 IPS LCD |
| Wi-Fi / BLE | Built in | ESP32-C6 over SDIO |
| Audio | ES8311 | ES8311 |
| SD card | SPI | SDMMC |
| Idle power modes | Screen off and CPU standby | Screen off only |
| IMU / RTC | Yes | No |

The S3 includes a [bubble level](assets/readme/s3-level.png) that uses the
onboard IMU. The P4 supports an optional OV5647 camera. With an SD card
mounted, tap the shutter to save the preview as a PNG in `DCIM/`. Both
boards can browse that folder in “相册” (Album).

**S3 standby.** With Bluetooth on and a phone paired, the screen can turn
off, but the S3 stays out of CPU standby so the phone can reconnect. The BLE
controller can sleep between radio events. Turning Bluetooth off keeps the
pairing and removes this restriction on CPU standby. You can
shut down or restart with the phone connected.

**Check the P4 chip revision before building.** The
[P4 defaults](sdkconfig.defaults.esp32p4) target ESP32-P4 revision **1.x**.
Wi-Fi and BLE require compatible [firmware for the onboard ESP32-C6](firmware/c6-cp/README.md).
The C6 has its own build and flash procedure. Local apps still work offline
if the ESP-Hosted link fails to start.

## Build

Start in a shell with ESP-IDF 6.1.1 activated, CMake 3.22 or newer and Ninja.
The [S3](dependencies.lock.esp32s3) and [P4](dependencies.lock.esp32p4)
dependency locks both select LVGL 9.6.1.

```sh
git clone --recurse-submodules https://github.com/MingYuan0415/MicroTech.git
cd MicroTech
python -m pip install -r requirements-asset-pipeline.txt
```

For an existing checkout, run `git submodule update --init --recursive` from
the repository root, then run the Python install command above.

Choose one target. The example builds the S3 reference product. For P4,
use `idf.py set-target esp32p4` on the first line. Switching targets replaces
the local `sdkconfig`, so save any private settings you need first.

```sh
idf.py set-target esp32s3
idf.py build
```

The first build prepares the managed components and `build/config/sdkconfig.h`
used by the simulator. You can do this without connecting a board.

**Build both reference products in parallel.** To check both boards with
repository defaults, use the [build wrapper](doc/agent-workflow.md). It keeps
each build in `.cache/agent/firmware/<product>/` and leaves the root
`sdkconfig` and `build/` intact. The flash command below uses the root build.

```sh
python3 tools/agent/mt.py build idf --products s3_reference,p4_reference --jobs 2
```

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
to simulate touch. **F1** acts as HOME and **F2** as POWER. This session starts
without the sample forecast. Choose `0` in the terminal to stop the simulator.

## First boot

Connect the board that matches the build. Run the following command from the
repository root to flash the firmware and resources, then open the serial
monitor. Press `Ctrl+]` to exit the monitor.

```sh
idf.py flash monitor
```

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
and download SD card files. With wallpaper support, a client can also apply
a photo to “照片时钟” or restore the lighthouse.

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
to the SD card when you switch apps.

Each build packages the selected fonts and images in `res`. Notes use the
separate `data` partition in the [16 MB partition table](partitions_16m_single_app_res_data.csv).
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
