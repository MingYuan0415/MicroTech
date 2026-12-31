**English** | [简体中文](README_ZH.md)

# Product Manifests

A product binds a board, a design target and the App set that ships in one
firmware image. The root `CMakeLists.txt` resolves the board first, then the
product, then expands `layers/apps/app_catalog.cmake` into sources, include
directories, firmware service requirements and App resource manifests. App
capabilities are validated against the selected board and product service
set. Host harnesses such as the simulator and integration suite reuse the same App
sources; the simulator also reuses the resource selection, and each harness
keeps its own service fakes.

| Product | Board | Purpose |
| --- | --- | --- |
| `s3_reference` | `waveshare_esp32_s3_touch_amoled_1_8` | Full S3 reference feature set, including Level and Album |
| `p4_reference` | `waveshare_esp32_p4_wifi6_touch_lcd_3_5` | P4 reference feature set with Camera and Album and without the IMU-only Level App |
| `mosaico_reference` | `espressif_esp_mosaico` | ESP-Mosaico 480×480 AMOLED reference feature set on ESP32-S31, with the S3 Apps plus Compass for the onboard sensors and Camera for optional left-slot modules. V1.0 and V1.2 use the same image |
| `minimal` | `waveshare_esp32_s3_touch_amoled_1_8` | Composition fixture: Home, Menu and Settings only |

Each `product.cmake` declares `MT_PRODUCT_ID`, `MT_PRODUCT_BOARD`,
`MT_PRODUCT_DESIGN_TARGET`, `MT_PRODUCT_SERVICE_CAPABILITIES`, the product
radio policy fields, `MT_PRODUCT_APPS`, `MT_PRODUCT_REQUIRED_APPS`, and
`MT_PRODUCT_FIRMWARE_REQUIRES`. The resolver inherits panel, platform,
system-PM and hosted-radio facts from the
selected board manifest and emits them into the generated product profile;
products never duplicate those facts. Products may add service capabilities
such as `radio`, but the board must declare `MT_BOARD_RADIO_SUPPORTED` for
that service. The product resolver validates board facts and App
requirements against the board manifest. SD and NAND share the same media
capability.

`mosaico_reference` declares `bt_headset` alongside `radio`. The resolver
emits `MT_PRODUCT_HAS_BT_HEADSET` for the Bluetooth headset page in both
firmware and the simulator.

For image exports and simulator geometry, the resolver reads
`BOARD_LCD_HOR_RES` and `BOARD_LCD_VER_RES` from the selected board's
`MT_BOARD_DISPLAY_PROFILE` header. It passes the pixel dimensions to CMake
consumers as `MT_PRODUCT_PANEL_WIDTH` and `MT_PRODUCT_PANEL_HEIGHT`.
`MT_PRODUCT_DEVICE_PANEL` remains the human-readable panel description.

`minimal` sets the optional `MT_PRODUCT_TEST_FIXTURE` flag to `ON`.
Automatic verification uses its `offline_boot` scenario to check Home,
Menu and Settings with radio disabled. Full-page reviews target the regular
products. Both `build idf --all` and the simulator build gate include `minimal`.

A fresh build with no selected target defaults to `esp32s31`.

Build a product explicitly with:

```sh
idf.py set-target esp32p4
idf.py -DMT_PRODUCT=p4_reference build
```

The agent wrapper discovers products and builds from repository defaults in
a private workspace for each product.

```sh
python3 tools/agent/mt.py list --products
python3 tools/agent/mt.py build idf --product p4_reference
```

The product is part of the build identity: changing the App set changes the
compiled sources and the packaged `res` partition. Run the product/catalog
configuration tests after any product or catalog change:

```sh
python3 tests/run_python_tests.py configuration resources
```
