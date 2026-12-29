# MicroTech LVGL host simulator (standalone; never included by the root
# ESP-IDF build). Configure with:
#   cmake -S sim -B build/sim -G Ninja
cmake_minimum_required(VERSION 3.22)
project(microtech_sim C CXX ASM)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Panel geometry is a compile-time choice: the framebuffer, SDL window, PNG
# encoder and agent info are all sized at build time. The selected product's
# board owns the panel geometry; select the product with -DSIM_PRODUCT, or let
# the default follow the product from the most recent root idf.py build.
get_filename_component(MT_ROOT "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)

set(SIM_FIRMWARE_BUILD "${MT_ROOT}/build" CACHE PATH
    "Firmware build providing the SDK configuration and managed components")
if(EXISTS "${SIM_FIRMWARE_BUILD}/CMakeCache.txt")
    load_cache("${SIM_FIRMWARE_BUILD}" READ_WITH_PREFIX _device_
               SDKCONFIG CMAKE_HOME_DIRECTORY)
endif()
if(NOT _device_CMAKE_HOME_DIRECTORY)
    set(_device_CMAKE_HOME_DIRECTORY "${MT_ROOT}")
endif()
set(SIM_COMPONENTS "${_device_CMAKE_HOME_DIRECTORY}/managed_components")
set(_sim_device_profile "${SIM_FIRMWARE_BUILD}/mt_product_profile.h")
set(_sim_default_product "")
if(EXISTS "${_sim_device_profile}")
    file(STRINGS "${_sim_device_profile}" _sim_product_lines
         REGEX "^#define MT_PRODUCT_NAME ")
    if(_sim_product_lines)
        list(GET _sim_product_lines 0 _sim_product_line)
        string(REGEX REPLACE
            "^#define MT_PRODUCT_NAME \"([^\"]+)\".*$" "\\1"
            _sim_default_product "${_sim_product_line}")
    endif()
endif()
if(NOT _sim_default_product)
    set(_sim_target "")
    set(_sim_device_config "${SIM_FIRMWARE_BUILD}/config/sdkconfig.h")
    if(EXISTS "${_sim_device_config}")
        file(STRINGS "${_sim_device_config}" _sim_target_lines
             REGEX "^#define CONFIG_IDF_TARGET ")
        if(_sim_target_lines)
            list(GET _sim_target_lines 0 _sim_target_line)
            string(REGEX REPLACE
                "^#define CONFIG_IDF_TARGET \"([^\"]+)\".*$" "\\1"
                _sim_target "${_sim_target_line}")
        endif()
    endif()
    if(_sim_target STREQUAL "esp32p4")
        set(_sim_default_product "p4_reference")
    elseif(_sim_target STREQUAL "esp32s3")
        set(_sim_default_product "s3_reference")
    else()
        set(_sim_default_product "mosaico_reference")
    endif()
endif()
set(SIM_PRODUCT "${_sim_default_product}" CACHE STRING
    "MicroTech product manifest used by the simulator; panel follows its board")
set(_sim_requested_product "${SIM_PRODUCT}")

include("${MT_ROOT}/products/products.cmake")
_mt_product_manifest_path("${_sim_requested_product}" _sim_product_manifest)
include("${_sim_product_manifest}")
set(_sim_default_board "${MT_PRODUCT_BOARD}")
if(NOT DEFINED _sim_default_board OR _sim_default_board STREQUAL "")
    message(FATAL_ERROR
        "Product '${_sim_requested_product}' has no MT_PRODUCT_BOARD")
endif()

include("${MT_ROOT}/layers/bsp/boards.cmake")
mt_resolve_board("" "${_sim_default_board}")
mt_resolve_product("${_sim_default_board}" "${_sim_requested_product}")
mt_validate_product_capabilities(
    "${MT_BOARD_HAL_CAPABILITIES}" "${MT_PRODUCT_SERVICE_CAPABILITIES}")
mt_product_expand_apps()

set(SIM_BSP_H_RES "${MT_PRODUCT_PANEL_WIDTH}")
set(SIM_BSP_V_RES "${MT_PRODUCT_PANEL_HEIGHT}")
if(NOT SIM_BSP_H_RES OR NOT SIM_BSP_V_RES)
    message(FATAL_ERROR
        "Cannot parse panel geometry from '${MT_BOARD_DISPLAY_PROFILE}'")
endif()
if(NOT ((SIM_BSP_H_RES EQUAL 320 AND SIM_BSP_V_RES EQUAL 480) OR
        (SIM_BSP_H_RES EQUAL 368 AND SIM_BSP_V_RES EQUAL 448) OR
        (SIM_BSP_H_RES EQUAL 480 AND SIM_BSP_V_RES EQUAL 480)))
    message(FATAL_ERROR
        "Simulator does not support panel ${SIM_BSP_H_RES}x${SIM_BSP_V_RES}; "
        "expected 368x448, 320x480 or 480x480")
endif()
set(SIM_PANEL "${SIM_BSP_H_RES}x${SIM_BSP_V_RES}" CACHE STRING
    "Derived from the selected product's board panel" FORCE)

if(NOT DEFINED SIM_STANDBY_PRODUCT OR
        NOT SIM_STANDBY_PRODUCT STREQUAL MT_PRODUCT_ID)
    if(MT_PRODUCT_SYSTEM_PM_SUPPORTED)
        set(SIM_STANDBY_SUPPORTED ON CACHE BOOL
            "Simulate a product with CPU standby support" FORCE)
    else()
        set(SIM_STANDBY_SUPPORTED OFF CACHE BOOL
            "Simulate a product with CPU standby support" FORCE)
    endif()
    set(SIM_STANDBY_PRODUCT "${MT_PRODUCT_ID}" CACHE INTERNAL
        "Product whose standby default produced SIM_STANDBY_SUPPORTED" FORCE)
endif()
set(SIM_PRODUCT_HEADER "${CMAKE_CURRENT_BINARY_DIR}/mt_product_profile.h")
mt_product_write_header("${SIM_PRODUCT_HEADER}")

if(NOT EXISTS "${SIM_COMPONENTS}/lvgl__lvgl/lvgl.h")
    message(FATAL_ERROR
        "managed_components/lvgl__lvgl is missing. Populate it with an "
        "idf.py build first; FetchContent fallback is forbidden.")
endif()
if(NOT EXISTS "${SIM_COMPONENTS}/espressif__cjson/cJSON")
    message(FATAL_ERROR
        "managed_components/espressif__cjson is missing. Populate it with "
        "an idf.py build first.")
endif()

find_package(SDL2 REQUIRED)
find_package(CURL REQUIRED)
find_package(Threads REQUIRED)

# ---- LVGL 9.6 from the repo tree (same bytes as the firmware) ----
set(LV_BUILD_CONF_PATH "${CMAKE_CURRENT_LIST_DIR}/lv_conf.h" CACHE PATH "" FORCE)
set(CONFIG_LV_BUILD_DEMOS OFF CACHE BOOL "" FORCE)
set(CONFIG_LV_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(CONFIG_LV_USE_THORVG_INTERNAL OFF CACHE BOOL "" FORCE)
add_subdirectory("${SIM_COMPONENTS}/lvgl__lvgl" lvgl_build)

# ---- FreeType 2.14.3 from the pinned in-tree component (no downloads) ----
set(FT_DISABLE_HARFBUZZ ON)
set(FT_DISABLE_BZIP2 ON)
set(FT_DISABLE_BROTLI ON)
set(FT_DISABLE_PNG ON)
set(FT_DISABLE_ZLIB ON)
set(SKIP_INSTALL_ALL TRUE)
set(BUILD_SHARED_LIBS OFF)
add_subdirectory(
    "${SIM_COMPONENTS}/espressif__freetype/freetype"
    freetype_build)
# Mirrors espressif__esp_lvgl_adapter/CMakeLists.txt:327-335.
target_compile_options(freetype PRIVATE
    -Wno-dangling-pointer -Wno-unused-but-set-variable)
target_compile_definitions(freetype PUBLIC
    FT_CONFIG_OPTION_ERROR_STRINGS FT_ERR_PREFIX=FT_Err_ FT2_BUILD_LIBRARY)
target_link_libraries(lvgl PUBLIC freetype)

# Mirror espressif__esp_lvgl_adapter 0.7.2: with LV_FREETYPE_USE_LVGL_PORT the
# stream opener must be LVGL's lv_ftsystem.c (F: volume), not FreeType's
# fopen-based ftsystem.c. LVGL 9.6 moved the port to src/font/freetype and that
# source uses FreeType internal-header aliases FreeType 2.14 no longer exports
# from ftheader.h.
set(SIM_LVGL_DIR "${SIM_COMPONENTS}/lvgl__lvgl")
set(SIM_LV_FTSYSTEM "${SIM_LVGL_DIR}/src/font/freetype/lv_ftsystem.c")
if(NOT EXISTS "${SIM_LV_FTSYSTEM}")
    set(SIM_LV_FTSYSTEM "${SIM_LVGL_DIR}/src/libs/freetype/lv_ftsystem.c")
endif()

get_target_property(SIM_FT_SOURCES freetype SOURCES)
list(FILTER SIM_FT_SOURCES EXCLUDE REGEX ".*/ftsystem\\.c$")
set_target_properties(freetype PROPERTIES SOURCES "${SIM_FT_SOURCES}")
target_sources(freetype PRIVATE "${SIM_LV_FTSYSTEM}")
target_include_directories(freetype PRIVATE "${SIM_LVGL_DIR}")
target_compile_definitions(freetype PRIVATE
    "LV_CONF_PATH=\"${CMAKE_CURRENT_LIST_DIR}/lv_conf.h\"" LV_KCONFIG_IGNORE
    "FT_INTERNAL_DEBUG_H=<freetype/internal/ftdebug.h>"
    "FT_INTERNAL_STREAM_H=<freetype/internal/ftstream.h>")
target_include_directories(freetype PRIVATE "${CMAKE_CURRENT_LIST_DIR}")

# LVGL 9.6 also carries the port source in the LVGL target; keep one copy.
if(EXISTS "${SIM_LVGL_DIR}/src/font/freetype/lv_ftsystem.c")
    get_target_property(SIM_LVGL_SOURCES lvgl SOURCES)
    if(SIM_LVGL_SOURCES)
        list(FILTER SIM_LVGL_SOURCES EXCLUDE
            REGEX ".*/src/font/freetype/lv_ftsystem\\.c$")
        set_target_properties(lvgl PROPERTIES SOURCES "${SIM_LVGL_SOURCES}")
    endif()
endif()

# ---- libpng from the in-tree component (screenshot encoder; host zlib) ----
set(PNG_SHARED OFF)
set(PNG_STATIC ON)
set(PNG_TESTS OFF)
set(PNG_TOOLS OFF)
set(PNG_HARDWARE_OPTIMIZATIONS OFF)
add_subdirectory("${SIM_COMPONENTS}/espressif__libpng/libpng"
    libpng_build)

# ---- Resource pipeline (host replica of main/CMakeLists.txt:50-206) ----
include("${CMAKE_CURRENT_LIST_DIR}/cmake/resources.cmake")

# ---- Generated sdkconfig mirror (device Kconfig is the single truth) ----
# build/config/sdkconfig.json is fully rewritten by every `idf.py build` and
# carries the locally expanded values (including the private weather
# endpoint/token); reconfigure whenever it or its inputs change so the sim
# mirror stays in lockstep with the firmware.
set(SIM_SDKCONFIG_AUTOCONF "${SIM_FIRMWARE_BUILD}/config/sdkconfig.h")
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/gen_inc")
set(SIM_SDKCONFIG_GENERATED "${CMAKE_CURRENT_BINARY_DIR}/gen_inc/sdkconfig.h")
target_include_directories(lvgl PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/gen_inc")
target_include_directories(freetype PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/gen_inc")
# Compare the mirror with the SDKCONFIG used by this firmware build.
if(NOT _device_SDKCONFIG)
    set(_device_SDKCONFIG "${_device_CMAKE_HOME_DIRECTORY}/sdkconfig")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${SIM_SDKCONFIG_AUTOCONF}"
    "${SIM_FIRMWARE_BUILD}/CMakeCache.txt"
    "${_device_SDKCONFIG}"
    "${MT_ROOT}/sdkconfig.defaults")
execute_process(
    COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_LIST_DIR}/cmake/gen_sdkconfig.py"
        "${MT_ROOT}" "${SIM_SDKCONFIG_AUTOCONF}" "${SIM_SDKCONFIG_GENERATED}.tmp"
        "${_device_SDKCONFIG}"
    RESULT_VARIABLE SIM_SDKCONFIG_RESULT)
if(NOT SIM_SDKCONFIG_RESULT EQUAL 0)
    message(FATAL_ERROR
        "sdkconfig mirror generation failed (see message above)")
endif()
# This header is force-included across the simulator.
file(COPY_FILE "${SIM_SDKCONFIG_GENERATED}.tmp" "${SIM_SDKCONFIG_GENERATED}" ONLY_IF_DIFFERENT)
file(REMOVE "${SIM_SDKCONFIG_GENERATED}.tmp")

# ---- layers under test (real sources; submodules stay untouched) ----
set(APP_CORE "${MT_ROOT}/layers/app_manager/app_core")
set(APP_THEME "${MT_ROOT}/layers/app_manager/app_theme")
set(MIDDLEWARE "${MT_ROOT}/layers/middleware/components")
set(APPS "${MT_ROOT}/layers/apps")

set(SIM_MUSIC_BACKEND "fake" CACHE STRING
    "Music backend: fake (UI-only) or real (QQ network + host decode)")
set_property(CACHE SIM_MUSIC_BACKEND PROPERTY STRINGS fake real)
if(NOT SIM_MUSIC_BACKEND STREQUAL "fake" AND
        NOT SIM_MUSIC_BACKEND STREQUAL "real")
    message(FATAL_ERROR "SIM_MUSIC_BACKEND must be fake or real")
endif()

set(SIM_LAYER_SOURCES
    "${MIDDLEWARE}/mt_log/src/mt_log.c"
    "${MIDDLEWARE}/event_bus/src/event_bus.c"
    "${MIDDLEWARE}/event_bus/src/event_bus_core.c"
    "${MIDDLEWARE}/nv_storage/src/nv_storage.c"
    "${MIDDLEWARE}/nv_storage/src/nv_storage_blob.c"
    "${MIDDLEWARE}/app_storage/src/app_storage.c"
    "${MIDDLEWARE}/timer_service/src/timer_service.c"
    "${MIDDLEWARE}/power_service/src/power_service.c"
    "${MIDDLEWARE}/imu_service/src/imu_service.c"
    "${MIDDLEWARE}/network_service/src/network_service.c"
    "${MIDDLEWARE}/network_service/src/network_request.c"
    "${MIDDLEWARE}/network_service/tests/host/network_http_fake.c"
    "${MIDDLEWARE}/time_service/src/time_service.c"
    "${MIDDLEWARE}/time_service/src/time_service_core.c"
    "${MIDDLEWARE}/chore_service/src/chore_service.c"
    "${MIDDLEWARE}/onboarding_service/src/onboarding_service.c"
    "${MIDDLEWARE}/weather_service/src/weather_service.c"
    "${MIDDLEWARE}/weather_service/src/weather_service_cache.c"
    "${MIDDLEWARE}/weather_service/src/weather_service_parse.c"
    "${MIDDLEWARE}/weather_service/src/weather_service_port.c"
    "${SIM_COMPONENTS}/espressif__cjson/cJSON/cJSON.c"
    "${MIDDLEWARE}/factory_reset_service/src/factory_reset_service.c"
    "${MIDDLEWARE}/connectivity_manager/src/connectivity_manager.c"
    "${MIDDLEWARE}/connectivity_manager/src/connectivity_operation.c"
    "${MIDDLEWARE}/connectivity_manager/src/connectivity_policy.c"
    "${MIDDLEWARE}/connectivity_manager/src/connectivity_radio.c"
    "${MIDDLEWARE}/connectivity_manager/src/connectivity_profiles.c"
    "${MIDDLEWARE}/connectivity_manager/src/connectivity_snapshot.c"
    "${MIDDLEWARE}/connectivity_manager/src/connectivity_profile_store.c"
    "${MIDDLEWARE}/wifi_service/src/wifi_service.c"
    "${MIDDLEWARE}/wifi_service/src/wifi_service_credentials.c"
    "${MIDDLEWARE}/wifi_service/src/wifi_service_worker.c"
    "${MIDDLEWARE}/wifi_service/src/wifi_service_worker_ops.c"
    "${MT_ROOT}/main/app_product_config.c"
    "${MIDDLEWARE}/sd_storage_service/src/sd_storage_service.c"
    "${MIDDLEWARE}/file_service/src/file_service.c"
    "${APP_THEME}/src/app_theme.c"
    "${APP_THEME}/src/app_theme_lvgl.c"
    "${APP_CORE}/src/app_manager_pm.c"
    "${APP_CORE}/src/app_manager_keymap.c"
    "${APP_CORE}/src/app_manager_pm_api.c"
    "${APP_CORE}/src/app_manager_pm_init.c"
    "${APP_CORE}/src/app_manager_pm_worker.c"
    "${APP_CORE}/src/app_manager_mailbox.c"
    "${APP_CORE}/src/app_manager_builtin.c"
    "${APP_CORE}/src/app_manager_back_gesture.c"
    "${APP_CORE}/src/app_manager_nav_model.c"
    "${APP_CORE}/src/app_manager_navigation.c"
    "${APP_CORE}/src/app_manager_presentation.c"
    "${APP_CORE}/src/app_manager_lifecycle.c"
    "${APP_CORE}/src/app_manager_lifecycle_api.c"
    "${APP_CORE}/src/app_manager_task_switcher.c"
    "${APP_CORE}/src/app_manager_power_menu.c"
    "${APP_CORE}/src/app_manager_power_view.c"
    "${APP_CORE}/src/app_manager_control_center.c"
    "${APP_CORE}/src/app_manager_control_detail.c"
    "${APP_CORE}/src/app_manager_charging.c"
    "${APP_CORE}/src/app_manager_display_diagnostics.c"
    "${APP_CORE}/src/app_manager_lvgl_adapter.c")

list(APPEND SIM_LAYER_SOURCES
    "${MIDDLEWARE}/music_service/src/music_service_cache.c"
    "${MIDDLEWARE}/music_service/src/music_queue_model.c"
    "${MIDDLEWARE}/music_service/src/music_snapshot.c")

if(SIM_MUSIC_BACKEND STREQUAL "real")
    list(APPEND SIM_LAYER_SOURCES
        "${MIDDLEWARE}/music_service/src/music_service.c"
        "${MIDDLEWARE}/music_service/src/music_queue_view.c"
        "${MIDDLEWARE}/music_service/src/music_persistence.c"
        "${MIDDLEWARE}/music_service/src/music_http.c"
        "${MIDDLEWARE}/music_service/src/music_media.c"
        "${MIDDLEWARE}/music_service/src/music_api.c"
        "${MIDDLEWARE}/music_service/src/music_auth.c"
        "${MIDDLEWARE}/music_service/src/music_catalog.c"
        "${MIDDLEWARE}/music_service/src/music_login_protocol.c"
        "${MIDDLEWARE}/music_service/src/music_profile.c")
endif()

# apps + fakes must land in the executable as sources (or whole-archive):
# with only the .ld fragment, GNU ld drops unreferenced objects and the
# .app_manager_apps section stays empty (app_manager_builtin.c gate).
#
# The App inventory is expanded from the product selection, matching firmware
# and integration. `apps_persistence.c` is firmware-only (it serves
# main/app_runtime.c), so the simulator skips it.
set(SIM_APP_SOURCES "")
foreach(_app_src IN LISTS MT_PRODUCT_APP_SOURCES)
    if(_app_src STREQUAL "${APPS}/common/src/apps_persistence.c")
        continue()
    endif()
    list(APPEND SIM_APP_SOURCES "${_app_src}")
endforeach()
unset(_app_src)
list(APPEND SIM_APP_SOURCES
    "ports/fakes/sim_fakes_services.c"
    "${MIDDLEWARE}/device_link_service/src/device_link_confirmation.c"
    "ports/fakes/sim_fakes_device_link.c"
    "ports/fakes/sim_wifi_port.c"
    "ports/sim_network_runtime.c"
    "${MIDDLEWARE}/recorder_service/src/recorder_service.c")

# App-private headers, expanded from the same product selection.
set(SIM_APP_INCLUDE_DIRS ${MT_PRODUCT_APP_INCLUDE_DIRS})
# Some simulator-only glue includes App-private headers for optional products
# (for example the agent's music page ids). Headers are harmless when the App
# source is not compiled; keep every catalog App's header directory visible so
# a minimal product can still build the simulator harness.
foreach(_app_id IN LISTS MT_APP_CATALOG_IDS)
    mt_app_dir_name("${_app_id}" _app_dir)
    if(EXISTS "${APPS}/${_app_dir}/src")
        list(APPEND SIM_APP_INCLUDE_DIRS "${APPS}/${_app_dir}/src")
    endif()
endforeach()
unset(_app_id)
unset(_app_dir)

set(SIM_PORT_SOURCES
    "apps/main_sim.c"
    "bsp/sim_bsp.c"
    "runtime/sim_runtime.c"
    "ports/sim_freertos.c"
    "ports/sim_lv_adapter.c"
    "ports/sim_mmap_assets.c"
    "ports/sim_fs.c"
    "ports/sim_nvs.c"
    "ports/sim_time.c"
    "ports/sim_http.c"
    "ports/sim_backends.c"
    "ports/sim_platform.c"
    "ports/sim_png.c"
    "agent/sim_agent_server.c"
    "agent/sim_agent_tree.c"
    "agent/sim_agent_query.c")

if("camera" IN_LIST MT_PRODUCT_SELECTED_APP_IDS)
    list(APPEND SIM_APP_SOURCES "ports/fakes/sim_fakes_camera.c")
endif()
if(MT_BOARD_ID STREQUAL "espressif_esp_mosaico")
    list(APPEND SIM_PORT_SOURCES "ports/fakes/sim_fakes_compass.c")
endif()
if("photo_service" IN_LIST MT_PRODUCT_APP_REQUIRES)
    list(APPEND SIM_LAYER_SOURCES
        "${MIDDLEWARE}/photo_service/src/photo_service.c"
        "${MIDDLEWARE}/photo_service/src/photo_store.c"
        "${MIDDLEWARE}/photo_service/src/photo_codec.c")
endif()

if(SIM_MUSIC_BACKEND STREQUAL "real" OR "photo_service" IN_LIST MT_PRODUCT_APP_REQUIRES)
    list(APPEND SIM_PORT_SOURCES "ports/sim_jpeg_dec.c")
    set_source_files_properties("ports/sim_jpeg_dec.c"
        PROPERTIES COMPILE_OPTIONS "-Wno-unused-parameter")
endif()

if(SIM_MUSIC_BACKEND STREQUAL "real")
    list(APPEND SIM_PORT_SOURCES
        "ports/sim_music_stream.c"
        "ports/sim_base64.c")
else()
    list(APPEND SIM_PORT_SOURCES
        "ports/fakes/sim_fakes_music.c")
endif()

add_executable(microtech_sim
    ${SIM_PORT_SOURCES}
    ${SIM_LAYER_SOURCES}
    ${SIM_APP_SOURCES})

target_include_directories(microtech_sim PRIVATE
    "${CMAKE_CURRENT_BINARY_DIR}/gen_inc"
    "${CMAKE_CURRENT_LIST_DIR}/stubs"
    "${CMAKE_CURRENT_LIST_DIR}/stubs/include"
    "${MT_ROOT}/main"
    "${CMAKE_CURRENT_LIST_DIR}/bsp"
    "${CMAKE_CURRENT_LIST_DIR}/ports"
    "${CMAKE_CURRENT_LIST_DIR}/ports/fakes"
    "${CMAKE_CURRENT_LIST_DIR}/runtime"
    "${CMAKE_CURRENT_LIST_DIR}/agent"
    "${SIM_COMPONENTS}/lvgl__lvgl/src"
    "${CMAKE_CURRENT_BINARY_DIR}"
    "${MT_ROOT}/layers/bsp/include"
    "${APP_CORE}/include"
    "${APP_CORE}/src"
    "${APP_THEME}/include"
    "${APPS}/common/include"
    ${SIM_APP_INCLUDE_DIRS}
    "${MIDDLEWARE}/mt_log/include"
    "${MIDDLEWARE}/event_bus/include"
    "${MIDDLEWARE}/power_service/include"
    "${MIDDLEWARE}/imu_service/include"
    "${MIDDLEWARE}/audio_service/include"
    "${MIDDLEWARE}/sd_storage_service/include"
    "${MIDDLEWARE}/file_service/include"
    "${MIDDLEWARE}/network_service/include"
    "${MIDDLEWARE}/network_service/tests/host"
    "${MIDDLEWARE}/network_http/include"
    "${MIDDLEWARE}/time_service/include"
    "${MIDDLEWARE}/time_service/src"
    "${MIDDLEWARE}/timer_service/include"
    "${MIDDLEWARE}/nv_storage/include"
    "${MIDDLEWARE}/app_storage/include"
    "${MIDDLEWARE}/recorder_service/include"
    "${MIDDLEWARE}/music_service/include"
    "${MIDDLEWARE}/music_service/src"
    "${CMAKE_CURRENT_LIST_DIR}/third_party"
    "${MIDDLEWARE}/chore_service/include"
    "${MIDDLEWARE}/onboarding_service/include"
    "${MIDDLEWARE}/weather_service/include"
    "${MIDDLEWARE}/weather_service/src"
    "${SIM_COMPONENTS}/espressif__cjson/cJSON"
    "${MIDDLEWARE}/connectivity_manager/include"
    "${MIDDLEWARE}/wifi_service/include"
    "${MIDDLEWARE}/wifi_service/src"
    "${MIDDLEWARE}/connectivity_manager/src"
    "${MIDDLEWARE}/device_link/include"
    "${MIDDLEWARE}/device_link_service/include"
    "${MIDDLEWARE}/device_link_service/src"
    "${MIDDLEWARE}/factory_reset_service/include"
    "${MIDDLEWARE}/ble_runtime/include")

# Production-config mirror is force-injected exactly like IDF does; HOST_TEST
# is deliberately NOT defined (mailbox must drain on the LVGL worker timer).
target_compile_definitions(microtech_sim PRIVATE
    APP_RESOURCES_ENABLED=1
    MT_CAMERA_SQUARE=$<STREQUAL:${MT_BOARD_ID},espressif_esp_mosaico>
    SIM_MOSAICO=$<STREQUAL:${MT_BOARD_ID},espressif_esp_mosaico>
    SIM_BSP_H_RES=${SIM_BSP_H_RES}U
    SIM_BSP_V_RES=${SIM_BSP_V_RES}U
    SIM_STANDBY_SUPPORTED=$<BOOL:${SIM_STANDBY_SUPPORTED}>
    MT_PRODUCT_ID="${MT_PRODUCT_ID}"
    "LV_CONF_PATH=\"${CMAKE_CURRENT_LIST_DIR}/lv_conf.h\""
    LV_KCONFIG_IGNORE)
if(SIM_MUSIC_BACKEND STREQUAL "real")
    target_compile_definitions(microtech_sim PRIVATE SIM_MUSIC_REAL=1)
endif()
if("camera" IN_LIST MT_PRODUCT_SELECTED_APP_IDS)
    target_include_directories(microtech_sim PRIVATE
        "${MIDDLEWARE}/camera_service/include")
endif()
if("photo_service" IN_LIST MT_PRODUCT_APP_REQUIRES)
    target_include_directories(microtech_sim PRIVATE "${MIDDLEWARE}/photo_service/include")
endif()
target_compile_options(microtech_sim PRIVATE
    -Wall -Wextra -Werror -Wpedantic -Wno-variadic-macros -UNDEBUG
    "-include;${SIM_SDKCONFIG_GENERATED}"
    "SHELL:-include ${SIM_PRODUCT_HEADER}")

# Keep the built-in app registry section alive (INSERT fragment script).
target_link_options(microtech_sim PRIVATE
    "-Wl,-T,${CMAKE_CURRENT_LIST_DIR}/cmake/app_builtin_apps.ld")

target_link_directories(microtech_sim PRIVATE ${SDL2_LIBRARY_DIRS})
target_link_libraries(microtech_sim PRIVATE
    lvgl
    png_static
    ${SDL2_LIBRARIES}
    CURL::libcurl
    Threads::Threads
    ${CMAKE_DL_LIBS}
    m)

add_dependencies(microtech_sim sim_resources)

# Optional sanitizer for the simulator + layers sources (third-party stays
# unsanitized; their correctness is covered by the firmware build).
set(SIM_SANITIZER "none" CACHE STRING "none|address|thread")
if(NOT SIM_SANITIZER STREQUAL "none")
    if(SIM_SANITIZER STREQUAL "address")
        set(SIM_SANITIZE_FLAGS -fsanitize=address,undefined
            -fno-omit-frame-pointer -fno-sanitize-recover=all)
    elseif(SIM_SANITIZER STREQUAL "thread")
        set(SIM_SANITIZE_FLAGS -fsanitize=thread -fno-omit-frame-pointer)
    else()
        message(FATAL_ERROR "Unsupported SIM_SANITIZER=${SIM_SANITIZER}")
    endif()
    target_compile_options(microtech_sim PRIVATE ${SIM_SANITIZE_FLAGS})
    target_link_options(microtech_sim PRIVATE ${SIM_SANITIZE_FLAGS})
endif()
