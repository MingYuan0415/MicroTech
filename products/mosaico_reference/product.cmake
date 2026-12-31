# MicroTech ESP-Mosaico reference product.
#
# The product owns App composition and runtime policy identity. Hardware
# capabilities remain in the selected board manifest; this file cannot declare
# a capability that the board does not implement.

set(MT_PRODUCT_ID "mosaico_reference")
set(MT_PRODUCT_BOARD "espressif_esp_mosaico")
set(MT_PRODUCT_DESIGN_TARGET "panel_480x480_touch_30hz")
set(MT_PRODUCT_SERVICE_CAPABILITIES radio bt_headset)
set(MT_PRODUCT_RADIO_ENABLED ON)
set(MT_PRODUCT_RADIO_OPTIONAL OFF)
set(MT_PRODUCT_FIRMWARE_REQUIRES camera_service)
set(MT_PRODUCT_APPS
    common
    home
    menu
    settings
    setup
    weather
    clock
    calendar
    calculator
    recorder
    files
    camera
    album
    level
    compass
    flybirds
    music
    notes
    diagnostics
)
set(MT_PRODUCT_REQUIRED_APPS home menu settings)
