zephyr_include_directories(include)

if((NOT CONFIG_ZMK_SPLIT) OR CONFIG_ZMK_SPLIT_ROLE_CENTRAL)
    # The keymap may be shared with builds that have no touchpad interface, so
    # the behavior is built whenever its node exists and does nothing there.
    target_sources_ifdef(CONFIG_DT_HAS_IHIROKY_BEHAVIOR_VIRTUAL_TOUCHPAD_ENABLED app PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src/behavior_virtual_touchpad.c)
endif()

if(CONFIG_ZMK_VIRTUAL_TOUCHPAD)
    target_sources(app PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src/gesture.c
        ${CMAKE_CURRENT_SOURCE_DIR}/src/usb_ptp.c
        ${CMAKE_CURRENT_SOURCE_DIR}/src/virtual_touchpad.c)
    target_sources_ifdef(CONFIG_ZMK_VIRTUAL_TOUCHPAD_STUDIO_RPC app PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src/studio_settings.c)
endif()
