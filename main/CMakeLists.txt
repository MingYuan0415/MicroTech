idf_build_get_property(_mt_target IDF_TARGET)
if(EXISTS "${CMAKE_BINARY_DIR}/mt_product_expansion.cmake")
    include("${CMAKE_BINARY_DIR}/mt_product_expansion.cmake")
endif()

idf_component_register(
    SRCS "app_main.c" "app_product_config.c" "app_runtime.c" "app_runtime_pm.c"
         "app_runtime_control.c" "app_runtime_power.c" "app_runtime_battery.c"
         "network_runtime.c" "app_network.c"
         "p4_radio_runtime.c"
         "fs_storage/fs_storage.c"
    INCLUDE_DIRS "." "${CMAKE_CURRENT_BINARY_DIR}"
    LDFRAGMENTS "linker.lf"
    PRIV_REQUIRES
        apps
        app_storage
        bsp
        chore_service
        mt_log
        fatfs
        littlefs
        esp_event
        esp_netif
        esp_partition
        espcoredump
        event_bus
        nv_storage
        time_service
        timer_service
        recorder_service
        onboarding_service
        weather_service
        music_service
        system_pm
        power_service
        battery_service
        imu_service
        audio_service
        sd_storage_service
        file_service
        connectivity_manager
        device_link_service
        device_link_file
        device_link_network
        network_http
        network_service
        factory_reset_service
        app_core
        app_theme
        esp_timer
        esp_hw_support
        esp_system
        esp_app_format
        app_update
        freertos
        heap
        lwip
        ${MT_PRODUCT_FIRMWARE_REQUIRES}
)

if(CONFIG_MAIN_CAMERA_PROBE AND MT_PRODUCT_ID STREQUAL "p4_reference")
    set(probe_dir "${PROJECT_DIR}/tools/camera_probe")
    target_sources(${COMPONENT_LIB} PRIVATE "${probe_dir}/camera_probe.c")
    target_include_directories(${COMPONENT_LIB} PRIVATE "${probe_dir}")
    target_compile_definitions(${COMPONENT_LIB} PRIVATE MT_CAMERA_PROBE=1)
    foreach(owner IN ITEMS apps camera_service photo_service app_core bsp)
        idf_component_get_property(owner_lib ${owner} COMPONENT_LIB)
        target_include_directories(${owner_lib} PRIVATE "${probe_dir}")
        target_compile_definitions(${owner_lib} PRIVATE MT_CAMERA_PROBE=1)
    endforeach()
endif()

target_include_directories(${COMPONENT_LIB} PRIVATE "${CMAKE_BINARY_DIR}")
target_compile_definitions(${COMPONENT_LIB} PRIVATE
    MT_PRODUCT_NAME="${MT_PRODUCT_ID}")
target_compile_options(${COMPONENT_LIB} PRIVATE
    "SHELL:-include ${MT_PRODUCT_HEADER}")

# 统一资源清单和分区打包规则。资源由 Apps/App Theme 所有，main 只负责聚合。
# 清单解析与暂存规则与 sim 共用：见 ../cmake/mt_app_resources.cmake。
include("${CMAKE_CURRENT_LIST_DIR}/../layers/apps/resource_manifest.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../layers/app_manager/app_theme/resource_manifest.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../cmake/mt_app_resources.cmake")

set(MT_APP_RESOURCE_RECORDS ${MICROTECH_APP_RESOURCE_RECORDS}
    ${MICROTECH_THEME_RESOURCE_RECORDS})
set(MT_APP_RESOURCE_RASTERIZER
    "${CMAKE_CURRENT_LIST_DIR}/../tools/asset_pipeline/svg2png.py")
idf_build_get_property(MT_APP_RESOURCE_PYTHON PYTHON)
if(CONFIG_ESP_LVGL_ADAPTER_ENABLE_FS)
    idf_component_get_property(MT_APP_RESOURCE_LVGL_DIR lvgl__lvgl COMPONENT_DIR)
    set(MT_APP_RESOURCE_CONVERTER "${MT_APP_RESOURCE_LVGL_DIR}/scripts/LVGLImage.py")
    if(NOT EXISTS "${MT_APP_RESOURCE_CONVERTER}")
        message(FATAL_ERROR "The locked LVGL component does not provide scripts/LVGLImage.py")
    endif()
    set(MT_APP_RESOURCE_ENABLE_FS 1)
    set(MT_APP_RESOURCE_STAGE_DIR "${CMAKE_CURRENT_BINARY_DIR}/app_res_fs")
else()
    set(MT_APP_RESOURCE_CONVERTER "")
    set(MT_APP_RESOURCE_ENABLE_FS 0)
    set(MT_APP_RESOURCE_STAGE_DIR "${CMAKE_CURRENT_BINARY_DIR}/app_res_raw")
endif()
set(MT_APP_RESOURCE_TMP_ROOT "${CMAKE_CURRENT_BINARY_DIR}")

mt_stage_app_resources()

set(APP_RESOURCE_ENABLED 0)
if(CONFIG_ESP_LVGL_ADAPTER_ENABLE_FS AND MT_APP_RESOURCE_RECORD_COUNT GREATER 0)
    set(APP_RESOURCE_ENABLED 1)
endif()

set(APP_RESOURCE_HEADER "${CMAKE_CURRENT_BINARY_DIR}/app_resources_generated.h")
set(APP_RESOURCE_FILE_COUNT_VALUE 0)
set(APP_RESOURCE_CHECKSUM_VALUE 0)
if(CONFIG_ESP_LVGL_ADAPTER_ENABLE_FS)
    set(APP_RESOURCE_FILE_COUNT_VALUE MMAP_RES_FILES)
    set(APP_RESOURCE_CHECKSUM_VALUE MMAP_RES_CHECKSUM)
endif()
set(APP_RESOURCE_IMAGE_ENTRIES "${MT_APP_RESOURCE_IMAGE_ENTRIES}")
configure_file("${CMAKE_CURRENT_LIST_DIR}/app_resources_generated.h.in"
    "${APP_RESOURCE_HEADER}" @ONLY)
target_include_directories(${COMPONENT_LIB} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_compile_definitions(${COMPONENT_LIB} PRIVATE
    APP_RESOURCES_ENABLED=${APP_RESOURCE_ENABLED})

add_custom_target(app_resources_stage DEPENDS ${MT_APP_RESOURCE_STAGED_FILES}
    "${MT_APP_RESOURCE_STAMP_FILE}")
if(CONFIG_ESP_LVGL_ADAPTER_ENABLE_FS)
    spiffs_create_partition_assets(res "${MT_APP_RESOURCE_STAGE_DIR}"
        FLASH_IN_PROJECT MMAP_FILE_SUPPORT_FORMAT ".mtf,.bin"
        DEPENDS ${MT_APP_RESOURCE_STAGED_FILES} "${MT_APP_RESOURCE_STAMP_FILE}")
    add_dependencies(${COMPONENT_LIB} assets_res_bin)
else()
    fatfs_create_rawflash_image(res "${MT_APP_RESOURCE_STAGE_DIR}" FLASH_IN_PROJECT)
    add_dependencies(fatfs_res_bin app_resources_stage)
endif()
