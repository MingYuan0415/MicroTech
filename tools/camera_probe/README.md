**English** | [简体中文](README_ZH.md)

# P4 camera probe

This tool compares a single ISP frame, its preview, the pixels submitted to
the display and an optional SD photo. [Device operations](../../doc/agent-workflow.md)
covers firmware builds and flashing. The display sample cannot show physical
panel color, tearing or motion blur.

## Configuration

The probe is off by default. For a configured P4 reference build, use
`idf.py menuconfig` to enable **MicroTech product integration → P4 camera
capture console for lab measurements**. The [defaults overlay](sdkconfig.defaults)
also enables it when generating a fresh P4 configuration. Rebuild and flash.
The console reserves 3,072,000 bytes of PSRAM for image samples at startup.
The host needs Python 3, Pillow and pyserial. Close other serial monitors.

## Capture

Run from the repository root. The default serial port is `/dev/ttyACM0`.
Use `--port` to select another port. Under WSL, `--windows` uses Windows
PowerShell for the TCP transfer when the hotspot is reachable only from Windows.

```sh
python3 tools/camera_probe/capture.py open stats snap close
python3 tools/camera_probe/capture.py open 'ae 46' 'isp 1120 1130 124 116' trace isp snap close --settle 15
python3 tools/camera_probe/capture.py open uart close
```

The second command is an example for a bright subject with a green cast.
`ae` sets the OV5647 auto-exposure target (20–100). The four ISP arguments
are red and blue gains in thousandths (700–1500), contrast (80–160) and
saturation (64–160). Bare `isp` reads the settings. Settings are volatile.
Reboot for the firmware defaults. `trace` samples one pixel per 8×8 preview
tile every fifth frame for 24 readings. `stats` measures submissions over
about ten seconds. Use the reported elapsed microseconds to compute rates.

## Data and ownership

Keep the board and host on a trusted LAN. `snap` captures in RAM. `shot`
also presses the shutter and saves a new PNG on the SD card. If transfer
fails, `get1` retries the completed sample before close or reset. Opening
a serial port can reset some boards. Use one download per invocation.
Each LAN download opens a temporary TCP listener on the station address
at port 39371 for one connection. A random token travels over USB serial
and TCP. The transfer is unencrypted. `uart` exports only the preview over USB.

The camera worker copies the frame before releasing it. The UI matches the
sequence and pixels, then records a contiguous full refresh. The save worker
reads the published file for `shot`. The host validates lengths and CRCs and
creates a new directory under `.cache/camera/` or at `--output`. Keep samples
private. Disable the probe, rebuild and flash after testing.

## Verification

Run from the repository root. The commands select the latest LAN sample.
Set `sample` to another capture file to inspect it instead.

```sh
python3 -m unittest discover -s tools/camera_probe
sample=$(ls -dt .cache/camera/*/sample.cam | head -n 1)
python3 tools/camera_probe/measure.py "$sample"
python3 tools/camera_probe/exposure.py "$(dirname "$sample")/preview.png"
```

The tests cover decoding, control syntax and image statistics. The analysis
compares RGB565 sampling methods and reports clipping and luma percentiles.
An optional `--roi X Y WIDTH HEIGHT` restricts the measurement region.
Timing, image quality and SD publication require a board.
