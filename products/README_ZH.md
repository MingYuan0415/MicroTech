[English](README.md) | **简体中文**

# 产品清单

产品把板卡、设计 target 和随固件发布的 App 集合绑定在一起。根 `CMakeLists.txt` 先解析板卡，再解析产品，最后由 `layers/apps/app_catalog.cmake` 展开为源文件、include、固件服务依赖与 App 资源清单；App capability 由所选板卡与产品服务能力共同校验。模拟器和集成测试复用同一份 App 源文件；模拟器还复用资源选择，各测试保留自己的服务 fake。

| 产品 | 板卡 | 用途 |
| --- | --- | --- |
| `s3_reference` | `waveshare_esp32_s3_touch_amoled_1_8` | S3 完整参考功能集，包含水平仪和相册 App |
| `p4_reference` | `waveshare_esp32_p4_wifi6_touch_lcd_3_5` | P4 参考功能集，包含相机和相册 App，不包含仅依赖 IMU 的水平仪 App |
| `mosaico_reference` | `espressif_esp_mosaico` | ESP-Mosaico 480×480 AMOLED 参考功能集，基于 ESP32-S31，在 S3 应用集的基础上增加使用板载传感器的指南针，以及支持可选左侧摄像头模块的相机。V1.0 与 V1.2 使用同一镜像 |
| `minimal` | `waveshare_esp32_s3_touch_amoled_1_8` | 组合测试用的最小产品：仅 Home、Menu、Settings |

每个 `product.cmake` 声明 `MT_PRODUCT_ID`、`MT_PRODUCT_BOARD`、`MT_PRODUCT_DESIGN_TARGET`、`MT_PRODUCT_SERVICE_CAPABILITIES`、产品 radio 策略字段、`MT_PRODUCT_APPS`、`MT_PRODUCT_REQUIRED_APPS` 与 `MT_PRODUCT_FIRMWARE_REQUIRES`。面板、平台、系统待机和 hosted radio 等板卡事实由所选板卡清单继承，产品清单不再重复声明；解析器会把它们写入生成的产品 profile，并校验板卡事实与 App 需求。产品可以增加 `radio` 这类服务能力，但板卡必须声明 `MT_BOARD_RADIO_SUPPORTED`。SD 与 NAND 共用媒体能力。

`mosaico_reference` 同时声明 `radio` 和 `bt_headset`。解析器生成
`MT_PRODUCT_HAS_BT_HEADSET`，在固件和模拟器中启用蓝牙耳机页面。

解析器从所选板卡的 `MT_BOARD_DISPLAY_PROFILE` 头文件读取 `BOARD_LCD_HOR_RES`、
`BOARD_LCD_VER_RES`，以 `MT_PRODUCT_PANEL_WIDTH` 和 `MT_PRODUCT_PANEL_HEIGHT`
向图片构建流程和模拟器传递实际像素尺寸。`MT_PRODUCT_DEVICE_PANEL` 保留为面板说明文字。

`minimal` 将可选字段 `MT_PRODUCT_TEST_FIXTURE` 设为 `ON`。自动验证通过
`offline_boot` 场景检查关闭无线功能时的 Home、Menu 和 Settings，完整页面审查
面向常规产品。`build idf --all` 和模拟器构建门禁均包含 `minimal`。

未选择 target 的全新构建默认使用 `esp32s31`。

显式选择产品构建：

```sh
idf.py set-target esp32p4
idf.py -DMT_PRODUCT=p4_reference build
```

Agent 工具能列出已注册的产品，并在各产品的独立工作区中使用仓库默认配置构建。

```sh
python3 tools/agent/mt.py list --products
python3 tools/agent/mt.py build idf --product p4_reference
```

产品是构建身份的一部分：改变 App 集合会改变参与编译的源文件和打包进 `res` 分区的资源。修改产品或 catalog 后运行产品/catalog 配置测试：

```sh
python3 tests/run_python_tests.py configuration resources
```
