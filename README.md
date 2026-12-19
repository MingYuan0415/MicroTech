**English** | [简体中文](README_ZH.md)

# MicroTech

MicroTech is ESP32 touchscreen firmware built with ESP-IDF and LVGL. Open an
hourly forecast from the watch face, check your calendar while recording a voice
memo, then pause the recording from Control Center. The same apps run on two
Waveshare boards and in a desktop simulator.

[Design](#how-it-works) · [Hardware](#hardware-support) · [Quick start](#quick-start) · [Code](#explore-the-code)

## In Action

*These desktop simulator screenshots use sample data. Select an image to view it at native resolution.*

| Watch face · S3 | Hourly view · S3 |
| :---: | :---: |
| [![Watch face with the time, current temperature and hourly forecast shortcut](assets/readme/s3-home.png)](assets/readme/s3-home.png) | [![Hourly temperature curve and chance of rain for each time slot](assets/readme/s3-hourly.png)](assets/readme/s3-hourly.png) |

**Check the weather from the watch face.** The seconds ring fills once a minute.
Tap the date for the calendar, the time for the clock, or “逐小时” (hourly) for
the temperature curve and chance of rain. Swipe left for your favorite apps.

| Recorder · P4 | Recorder card · P4 |
| :---: | :---: |
| [![Recorder ready to start, with available storage and a playback library](assets/readme/p4-recorder.png)](assets/readme/p4-recorder.png) | [![Control Center showing four seconds recorded and controls to pause or stop](assets/readme/p4-recorder-card.png)](assets/readme/p4-recorder-card.png) |

**Keep recording while you switch apps.** Tap “开始” (start), return to the watch
face, then swipe down from the top and scroll to the recorder card. You can pause,
resume or stop there. The recorder saves WAV files to the SD card for playback
from the library.

| Music · S3 | Bubble level · S3 |
| :---: | :---: |
| [![Music player showing the track, synchronized lyrics, progress and queue position](assets/readme/s3-music.png)](assets/readme/s3-music.png) | [![Bubble level showing the direction of tilt and angles on two axes](assets/readme/s3-level.png)](assets/readme/s3-level.png) |

**Music.** Connect to Wi-Fi and scan a QR code to sign in to QQ Music. Browse
playlists, edit the queue and follow synchronized lyrics.

**Bubble level.** The S3 board's inertial sensor (IMU) drives the bubble and
angle readings. You can set the current position as the zero reference.

Both boards also include a timer, stopwatch, focus sessions, notes and to-do
lists, a calculator, an SD file browser and the game “飞鸟” (Flybirds).

## How It Works

At build time, a [product manifest](products/README.md) pairs a board and a
display design target with a set of apps. The level app requires an IMU.
Only the S3 board provides one, so the P4 build omits the app and its assets.

```mermaid
flowchart TD
    product["Product manifest"] --> apps["Selected LVGL apps and assets"]
    apps --> manager["App Manager"]
    apps --> services["Background services"]
    manager --> ports["Hardware interfaces"]
    services --> ports
    ports --> board["S3 / P4 board drivers"]
    ports --> host["Desktop simulator adapters"]
```

**Navigation and app lifetime.** Each app declares its entry point, page routes
and optional Control Center card. The launcher builds its list from the app
registry. Double-press HOME to see recent tasks. When you switch back, App
Manager runs the page lifecycle callbacks that restore the UI and subscriptions.

**One weather feed, two views.** The `weather_service` background worker resolves
the location, fetches forecasts and manages the cache. The watch face and the
weather app read immutable snapshots. Neither waits for a network request or
parses JSON while drawing. When readings go stale, the UI flags them and shows
the last known update time.

**A recording outlives its page.** The recorder page and the Control Center card
both send commands to `recorder_service` and read the same recording state. A
dedicated worker holds the audio session and writes to the SD card. Returning to
the watch face leaves that session running.

## Hardware Support

The default builds target two Waveshare boards:

- `s3_reference` — ESP32-S3-Touch-AMOLED-1.8
- `p4_reference` — ESP32-P4-WIFI6-Touch-LCD-3.5

| Feature | ESP32-S3 | ESP32-P4 |
| --- | --- | --- |
| Display | 368 × 448 AMOLED touch | 320 × 480 LCD touch |
| Wi-Fi / BLE | Native | Onboard ESP32-C6 over SDIO |
| Power | Screen off, CPU standby and wake, RTC | Screen off only; CPU stays awake |
| Audio | ES8311 | ES8311 |
| SD card | SPI | SDMMC |
| Level | Onboard IMU | No IMU |

Wireless connectivity on the P4 requires a separate
[ESP32-C6 firmware image](firmware/c6-cp/README.md). If the ESP-Hosted link
fails to start, the display and local services remain available offline.

## Desktop Simulator

The simulator builds the same apps, theme and App Manager for the selected
product's screen size. Inject weather, music and orientation data, then use
JSON-RPC to simulate touches, inspect the widget tree and capture the screen.
You can test the forecast shortcut on the watch face or check what the user
sees when the network goes offline.

Radio connections, physical audio input and output, display timing and standby
power consumption need hardware checks. See the [simulator guide](sim/README.md).

## Quick Start

Use a shell with **ESP-IDF 6.1.x** activated, CMake 3.22+ and Ninja. This example
builds for the S3. For the P4, replace `esp32s3` with `esp32p4`.

```sh
git clone --recurse-submodules https://github.com/MingYuan0415/MicroTech.git
cd MicroTech
python -m pip install -r requirements-asset-pipeline.txt
idf.py set-target esp32s3
idf.py build
```

For an existing checkout, run `git submodule update --init --recursive` from
the repository root instead of cloning. The first build also prepares the
managed components and configuration the simulator needs.

**Reproduce the watch face.** After the first build, install the host dependencies
in the [simulator guide](sim/README.md). This command loads sample weather for
the selected product and prints the screenshot directory. It requires no board,
graphical session or weather account.

```sh
python3 tools/agent/mt.py ui --pages home/root --state current_weather
```

**Try the controls.** In a graphical session, launch the simulator with the
simulated music backend. Choose `1` to start, select `home` and choose `2` for
offline mode. The interactive session starts without the sample weather.

```sh
SIM_MUSIC_BACKEND=fake python3 sim/dev.py
```

**Run on a board.** Connect the board and run `idf.py flash monitor` from the
repository root. The first-run wizard lets you provision Wi-Fi from a phone
or enter the network details on the device.

**Enable live weather (optional).** Run `idf.py menuconfig` after selecting
the target. Under `MicroTech product integration`, set `Weather server base URL`
to the HTTPS origin of your `mt-server` instance and `Weather device token` to
the token it issued, without the `Bearer ` prefix. Rebuild and flash the board.
If either field is empty, the weather page shows “服务未配置” (service not configured).
The token is stored in plaintext in `sdkconfig` and compiled into the firmware.

## Explore the Code

- [Firmware entry point](main/) and [product manifests](products/README.md): service startup and app selection.
- [Built-in apps](https://github.com/MingYuan0415/apps/blob/main/README.md) and [App Manager](https://github.com/MingYuan0415/app_manager/blob/main/README.md): pages, navigation, task switching and Control Center.
- [Middleware](https://github.com/MingYuan0415/middleware/blob/main/README.md) and [board support](https://github.com/MingYuan0415/bsp/blob/main/README.md): networking, audio, storage and power management.
- [Device Link protocol](https://github.com/MingYuan0415/mt-device-link-contract/blob/main/README.md): Wi-Fi provisioning and location sharing over BLE.
- [Development guide](AGENTS.md) and [build and test guide](doc/verification.md): project conventions and checks for each type of change.

## Disclaimer and License

MicroTech is a personal hobby project with no warranty, maintenance commitment
or technical support. It is licensed under the [MIT License](LICENSE).
