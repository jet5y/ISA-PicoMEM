add_library(ne2000 INTERFACE)

target_include_directories(ne2000 INTERFACE
    ${CMAKE_CURRENT_LIST_DIR}
    ${CMAKE_CURRENT_LIST_DIR}/ne2000
)

# Core DP8390 emulator -- transport-agnostic.
target_sources(ne2000 INTERFACE
    ${CMAKE_CURRENT_LIST_DIR}/ne2000.c
)

# Pick exactly ONE backend TU per build. Selection is driven by the
# active board (PICOMEM_BOARD / PICO_BOARD) to avoid dependency on the
# order in which CMake variables are set.
# - WonderMCA -> W5500 backend TU is added in src/wondermca/CMakeLists.txt
# - Anything else -> default CYW43 (Pico W) backend
if(PICOMEM_BOARD STREQUAL "WONDERMCA_10")
    # W5500 backend lives in the WonderMCA submodule (see
    # src/wondermca/CMakeLists.txt). Do NOT link CYW43.
else()
    target_sources(ne2000 INTERFACE
        ${CMAKE_CURRENT_LIST_DIR}/backends/cyw43_backend.c
    )
    target_link_libraries(ne2000 INTERFACE
        pico_cyw43_arch_none
    )
    # Web page to see the SD content (Needs the RP2350 RAM)
    if(PICOMEM_BOARD STREQUAL "PICOMEM_20")
        target_sources(ne2000 INTERFACE
            ${CMAKE_CURRENT_LIST_DIR}/../pm_web/pm_webnet.c
            ${CMAKE_CURRENT_LIST_DIR}/../pm_web/web_server.c
            ${CMAKE_CURRENT_LIST_DIR}/../pm_web/web_util.c
            ${CMAKE_CURRENT_LIST_DIR}/../pm_web/web_floppy.cpp
            ${CMAKE_CURRENT_LIST_DIR}/../pm_libs/pm_undo.c
            ${CMAKE_CURRENT_LIST_DIR}/../pm_libs/pm_edit.c
            ${CMAKE_CURRENT_LIST_DIR}/../pm_web/web_screen.cpp
            ${CMAKE_CURRENT_LIST_DIR}/../pm_web/web_blank.c
            ${CMAKE_CURRENT_LIST_DIR}/../pm_web/pm_clock.cpp
            ${PICO_SDK_PATH}/lib/lwip/src/netif/ethernet.c
        )
        target_include_directories(ne2000 INTERFACE ${CMAKE_CURRENT_LIST_DIR}/../pm_web)
        target_compile_definitions(ne2000 INTERFACE PM_WEB=1)
        target_link_libraries(ne2000 INTERFACE pico_lwip_core pico_lwip_core4 pico_lwip_arch)
    endif()
endif()