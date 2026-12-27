# Query the same resolvers as the firmware without configuring an IDF build.
cmake_minimum_required(VERSION 3.22)
get_filename_component(root "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
include("${root}/layers/bsp/boards.cmake")
include("${root}/products/products.cmake")

function(describe_product manifest)
    get_filename_component(directory "${manifest}" DIRECTORY)
    get_filename_component(product "${directory}" NAME)
    include("${manifest}")
    mt_resolve_board("" "${MT_PRODUCT_BOARD}")
    mt_resolve_product("${MT_BOARD_ID}" "${product}")
    mt_validate_product_capabilities("${MT_BOARD_HAL_CAPABILITIES}"
                                     "${MT_PRODUCT_SERVICE_CAPABILITIES}")
    file(RELATIVE_PATH board_file "${root}" "${MT_BOARD_MANIFEST}")
    message(STATUS "product|${MT_PRODUCT_ID}|${MT_BOARD_ID}|${MT_BOARD_TARGET}|"
        "${board_file}|${MT_BOARD_KCONFIG_SYMBOL}|${MT_PRODUCT_DESIGN_TARGET}|"
        "${MT_PRODUCT_APPS}|${MT_PRODUCT_TEST_FIXTURE}")
endfunction()

file(GLOB manifests "${MT_PRODUCTS_DIR}/*/product.cmake")
foreach(manifest IN LISTS manifests)
    describe_product("${manifest}")
endforeach()
