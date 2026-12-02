# Pico Held 2 app support
#
#   add_subdirectory(<path to>/app_support ph2_app_support)
#   target_link_libraries(my_app ph2_app_support)        # power latch, return to launcher
#   target_link_libraries(my_app ph2_settings)           # shared settings (needs FatFs, e.g. pico_fatfs)

if (NOT TARGET ph2_app_support)
    add_library(ph2_app_support INTERFACE)

    target_sources(ph2_app_support INTERFACE
        ${CMAKE_CURRENT_LIST_DIR}/ph2_app.c
        ${CMAKE_CURRENT_LIST_DIR}/ph2_chain.c
    )

    target_include_directories(ph2_app_support INTERFACE ${CMAKE_CURRENT_LIST_DIR})

    target_link_libraries(ph2_app_support INTERFACE
        pico_stdlib
        pico_bootrom
        pico_runtime_init
        hardware_gpio
        hardware_resets
        hardware_sync
        hardware_watchdog
        hardware_xip_cache
    )
endif()

if (NOT TARGET ph2_settings)
    add_library(ph2_settings INTERFACE)

    target_sources(ph2_settings INTERFACE
        ${CMAKE_CURRENT_LIST_DIR}/ph2_settings.c
    )

    target_include_directories(ph2_settings INTERFACE ${CMAKE_CURRENT_LIST_DIR})

    # ff.h must be on the include path (pico_fatfs provides it)
endif()
