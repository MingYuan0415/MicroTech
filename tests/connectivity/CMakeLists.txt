cmake_minimum_required(VERSION 3.16)
project(mt_connectivity_pipeline_tests LANGUAGES C)

enable_testing()
find_package(Threads REQUIRED)

set(CONNECTIVITY_SANITIZER "none" CACHE STRING
    "Host-test sanitizer: none, address, or thread")
set_property(CACHE CONNECTIVITY_SANITIZER PROPERTY STRINGS
    none address thread)
find_program(CONNECTIVITY_SETARCH setarch)

get_filename_component(PROJECT_ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
set(APP_CORE "${PROJECT_ROOT}/layers/app_manager/app_core")
set(APPS "${PROJECT_ROOT}/layers/apps")
set(MIDDLEWARE "${PROJECT_ROOT}/layers/middleware/components")
set(WIFI_SERVICE "${MIDDLEWARE}/wifi_service")
set(CONNECTIVITY_MANAGER "${MIDDLEWARE}/connectivity_manager")
set(MANAGER_SOURCES
    "${CONNECTIVITY_MANAGER}/src/connectivity_manager.c"
    "${CONNECTIVITY_MANAGER}/src/connectivity_operation.c"
    "${CONNECTIVITY_MANAGER}/src/connectivity_policy.c"
    "${CONNECTIVITY_MANAGER}/src/connectivity_radio.c"
    "${CONNECTIVITY_MANAGER}/src/connectivity_profiles.c"
    "${CONNECTIVITY_MANAGER}/src/connectivity_snapshot.c"
    "${CONNECTIVITY_MANAGER}/src/connectivity_status.c"
    "${CONNECTIVITY_MANAGER}/src/connectivity_profile_store.c")

add_executable(test_connectivity_pipeline
    test_connectivity_pipeline.c
    host/freertos_host.c
    host/host_dynamic_semaphore.c
    host/host_mailbox_port.c
    host/nv_storage_fake.c
    host/wifi_service_port_fake.c
    ${MANAGER_SOURCES}
    "${WIFI_SERVICE}/src/wifi_service.c"
    "${WIFI_SERVICE}/src/wifi_service_credentials.c"
    "${WIFI_SERVICE}/src/wifi_service_worker.c"
    "${WIFI_SERVICE}/src/wifi_service_worker_ops.c"
    "${MIDDLEWARE}/event_bus/src/event_bus.c"
    "${MIDDLEWARE}/event_bus/src/event_bus_core.c"
    "${APP_CORE}/src/app_manager_mailbox.c"
    "${APPS}/setup_app/src/setup_wifi_adapter.c"
)

target_compile_features(test_connectivity_pipeline PRIVATE c_std_11)
target_compile_definitions(test_connectivity_pipeline PRIVATE
    HOST_TEST=1
    CONNECTIVITY_MANAGER_RADIO_INIT_WAIT_MS=300
    CONNECTIVITY_MANAGER_RADIO_WAIT_MS=300
    WIFI_SERVICE_TESTING=1
    WIFI_SERVICE_RETRY_DELAY_1_MS=100
    WIFI_SERVICE_RETRY_DELAY_2_MS=200
    WIFI_SERVICE_RETRY_DELAY_3_MS=400
    WIFI_SERVICE_ASSOCIATION_TIMEOUT_MS=150
    WIFI_SERVICE_DHCP_TIMEOUT_MS=150)
target_include_directories(test_connectivity_pipeline PRIVATE
    host/include
    host/idf/include
    "${CONNECTIVITY_MANAGER}/include"
    "${CONNECTIVITY_MANAGER}/src"
    "${WIFI_SERVICE}/include"
    "${WIFI_SERVICE}/src"
    "${MIDDLEWARE}/event_bus/include"
    "${MIDDLEWARE}/nv_storage/include"
    "${APP_CORE}/include"
    "${APP_CORE}/src"
    "${APPS}/setup_app/src"
)
target_compile_options(test_connectivity_pipeline PRIVATE
    -include "${PROJECT_ROOT}/tests/host/sdkconfig.h"
    -Wall
    -Wextra
    -Werror
    -Wpedantic
    -Wno-variadic-macros
    -UNDEBUG
)
target_link_libraries(test_connectivity_pipeline PRIVATE Threads::Threads)

add_executable(test_wifi_cycle
    test_wifi_cycle.c
    host/freertos_host.c
    host/host_dynamic_semaphore.c
    host/host_mailbox_port.c
    host/nv_storage_fake.c
    host/wifi_service_port_fake.c
    ${MANAGER_SOURCES}
    "${WIFI_SERVICE}/src/wifi_service.c"
    "${WIFI_SERVICE}/src/wifi_service_credentials.c"
    "${WIFI_SERVICE}/src/wifi_service_worker.c"
    "${WIFI_SERVICE}/src/wifi_service_worker_ops.c"
    "${MIDDLEWARE}/event_bus/src/event_bus.c"
    "${MIDDLEWARE}/event_bus/src/event_bus_core.c"
    "${APP_CORE}/src/app_manager_mailbox.c"
)
target_compile_features(test_wifi_cycle PRIVATE c_std_11)
target_compile_definitions(test_wifi_cycle PRIVATE
    HOST_TEST=1 WIFI_SERVICE_TESTING=1
    WIFI_SERVICE_RETRY_DELAY_1_MS=100 WIFI_SERVICE_RETRY_DELAY_2_MS=200
    WIFI_SERVICE_RETRY_DELAY_3_MS=400 WIFI_SERVICE_ASSOCIATION_TIMEOUT_MS=150
    WIFI_SERVICE_DHCP_TIMEOUT_MS=150 WIFI_SERVICE_SCAN_TIMEOUT_MS=300)
target_include_directories(test_wifi_cycle PRIVATE
    host/include host/idf/include
    "${CONNECTIVITY_MANAGER}/include" "${CONNECTIVITY_MANAGER}/src"
    "${WIFI_SERVICE}/include" "${WIFI_SERVICE}/src"
    "${MIDDLEWARE}/event_bus/include" "${MIDDLEWARE}/nv_storage/include"
    "${APP_CORE}/include" "${APP_CORE}/src")
target_compile_options(test_wifi_cycle PRIVATE
    -include "${PROJECT_ROOT}/tests/host/sdkconfig.h"
    -Wall -Wextra -Werror -Wpedantic -Wno-variadic-macros -UNDEBUG)
target_link_libraries(test_wifi_cycle PRIVATE Threads::Threads)

add_executable(test_wifi_service_idf_port
    test_wifi_service_idf_port.c
    host/wifi_service_idf_fake.c
    "${WIFI_SERVICE}/src/wifi_service_idf_port.c"
    "${WIFI_SERVICE}/src/wifi_service_credentials.c"
)
target_compile_features(test_wifi_service_idf_port PRIVATE c_std_11)
target_include_directories(test_wifi_service_idf_port PRIVATE
    host/idf/include
    host/include
    "${WIFI_SERVICE}/include"
    "${WIFI_SERVICE}/src"
    "${MIDDLEWARE}/event_bus/include"
)
target_compile_options(test_wifi_service_idf_port PRIVATE
    -include "${PROJECT_ROOT}/tests/host/sdkconfig.h"
    -Wall
    -Wextra
    -Werror
    -Wpedantic
    -UNDEBUG
)

add_executable(test_connectivity_policy test_connectivity_policy.c
    "${CONNECTIVITY_MANAGER}/src/connectivity_policy.c"
    "${CONNECTIVITY_MANAGER}/src/connectivity_operation.c")
target_compile_features(test_connectivity_policy PRIVATE c_std_11)
target_include_directories(test_connectivity_policy PRIVATE
    host/include host/idf/include
    "${CONNECTIVITY_MANAGER}/include" "${CONNECTIVITY_MANAGER}/src"
    "${WIFI_SERVICE}/include" "${MIDDLEWARE}/event_bus/include")
target_compile_options(test_connectivity_policy PRIVATE
    -include "${PROJECT_ROOT}/tests/host/sdkconfig.h"
    -Wall -Wextra -Werror -Wpedantic -Wno-variadic-macros -UNDEBUG)

add_library(connectivity_sanitizer INTERFACE)
target_link_libraries(test_connectivity_policy PRIVATE connectivity_sanitizer)
target_link_libraries(test_connectivity_pipeline PRIVATE connectivity_sanitizer)
target_link_libraries(test_wifi_cycle PRIVATE connectivity_sanitizer)
target_link_libraries(test_wifi_service_idf_port PRIVATE connectivity_sanitizer)
if(CONNECTIVITY_SANITIZER STREQUAL "address")
    target_compile_options(connectivity_sanitizer INTERFACE
        -fsanitize=address,undefined
        -fno-omit-frame-pointer
        -fno-sanitize-recover=all
    )
    target_link_options(connectivity_sanitizer INTERFACE
        -fsanitize=address,undefined
        -fno-omit-frame-pointer
        -fno-sanitize-recover=all
    )
elseif(CONNECTIVITY_SANITIZER STREQUAL "thread")
    target_compile_options(connectivity_sanitizer INTERFACE
        -fsanitize=thread
        -fno-omit-frame-pointer
    )
    target_link_options(connectivity_sanitizer INTERFACE
        -fsanitize=thread
        -fno-omit-frame-pointer
    )
elseif(NOT CONNECTIVITY_SANITIZER STREQUAL "none")
    message(FATAL_ERROR
        "Unsupported CONNECTIVITY_SANITIZER=${CONNECTIVITY_SANITIZER}")
endif()

if(CONNECTIVITY_SANITIZER STREQUAL "thread" AND
        CONNECTIVITY_SETARCH AND CMAKE_SYSTEM_PROCESSOR STREQUAL "x86_64")
    set(CONNECTIVITY_TEST_LAUNCHER ${CONNECTIVITY_SETARCH} x86_64 -R)
endif()
foreach(suite connectivity_policy wifi_cycle connectivity_pipeline wifi_service_idf_port)
    add_test(NAME ${suite} COMMAND ${CONNECTIVITY_TEST_LAUNCHER} $<TARGET_FILE:test_${suite}>)
endforeach()
set_tests_properties(wifi_cycle PROPERTIES TIMEOUT 20)
set_tests_properties(connectivity_pipeline PROPERTIES TIMEOUT 40)
set_tests_properties(wifi_service_idf_port PROPERTIES TIMEOUT 10)

add_executable(test_network_service test_network_service.c
    "${MIDDLEWARE}/network_service/src/network_service.c")
target_include_directories(test_network_service PRIVATE "${MIDDLEWARE}/network_service/include")
target_compile_options(test_network_service PRIVATE -Wall -Wextra -Werror -Wpedantic -UNDEBUG)
target_link_libraries(test_network_service PRIVATE Threads::Threads)
add_test(NAME network_service COMMAND test_network_service)
