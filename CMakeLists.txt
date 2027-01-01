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
    if(CONFIG_ZMK_VIRTUAL_TOUCHPAD_STUDIO_RPC)
        target_sources(app PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src/studio_settings.c)

        list(APPEND CMAKE_MODULE_PATH ${ZEPHYR_BASE}/modules/nanopb)
        include(nanopb)
        set(NANOPB_GENERATE_CPP_APPEND_PATH TRUE)
        set(NANOPB_GENERATE_CPP_STANDALONE OFF)

        # Adding the generated sources to app directly causes build issues; use a library.
        zephyr_library()
        nanopb_generate_cpp(proto_srcs proto_hdrs RELPATH ${CMAKE_CURRENT_SOURCE_DIR}
            ${CMAKE_CURRENT_SOURCE_DIR}/proto/ihiroky/virtual_touchpad/virtual_touchpad.proto)
        target_include_directories(${ZEPHYR_CURRENT_LIBRARY} PUBLIC ${CMAKE_CURRENT_BINARY_DIR})
        target_sources(${ZEPHYR_CURRENT_LIBRARY} PRIVATE ${proto_srcs} ${proto_hdrs})
        target_include_directories(app PUBLIC ${CMAKE_CURRENT_BINARY_DIR}/proto)
        add_dependencies(app ${ZEPHYR_CURRENT_LIBRARY})
    endif()
endif()
