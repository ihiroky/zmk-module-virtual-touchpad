/*
 * Copyright (c) 2026 ihiroky
 *
 * SPDX-License-Identifier: MIT
 */

#define DT_DRV_COMPAT ihiroky_behavior_virtual_touchpad

#include <drivers/behavior.h>
#include <zephyr/device.h>
#include <zmk/behavior.h>

#include <dt-bindings/virtual_touchpad/virtual_touchpad.h>
#include <virtual_touchpad/virtual_touchpad.h>

#if IS_ENABLED(CONFIG_ZMK_BEHAVIOR_METADATA)

static const struct behavior_parameter_value_metadata modes[] = {
    {
        .display_name = "2-Finger Scroll",
        .type = BEHAVIOR_PARAMETER_VALUE_TYPE_VALUE,
        .value = VTP_SCROLL,
    },
    {
        .display_name = "Pinch Zoom",
        .type = BEHAVIOR_PARAMETER_VALUE_TYPE_VALUE,
        .value = VTP_ZOOM,
    },
    {
        .display_name = "3-Finger Swipe/Tap",
        .type = BEHAVIOR_PARAMETER_VALUE_TYPE_VALUE,
        .value = VTP_3F,
    },
    {
        .display_name = "4-Finger Swipe/Tap",
        .type = BEHAVIOR_PARAMETER_VALUE_TYPE_VALUE,
        .value = VTP_4F,
    },
};

static const struct behavior_parameter_metadata_set mode_set = {
    .param1_values = modes,
    .param1_values_len = ARRAY_SIZE(modes),
};

static const struct behavior_parameter_metadata metadata = {
    .sets = &mode_set,
    .sets_len = 1,
};

#endif

static int on_pressed(struct zmk_behavior_binding *binding,
                      struct zmk_behavior_binding_event event) {
    if (IS_ENABLED(CONFIG_ZMK_VIRTUAL_TOUCHPAD)) {
        virtual_touchpad_hold(binding->param1);
    }
    return ZMK_BEHAVIOR_OPAQUE;
}

static int on_released(struct zmk_behavior_binding *binding,
                       struct zmk_behavior_binding_event event) {
    if (IS_ENABLED(CONFIG_ZMK_VIRTUAL_TOUCHPAD)) {
        virtual_touchpad_release(binding->param1);
    }
    return ZMK_BEHAVIOR_OPAQUE;
}

static const struct behavior_driver_api api = {
    .binding_pressed = on_pressed,
    .binding_released = on_released,
    .locality = BEHAVIOR_LOCALITY_CENTRAL,
#if IS_ENABLED(CONFIG_ZMK_BEHAVIOR_METADATA)
    .parameter_metadata = &metadata,
#endif
};

BEHAVIOR_DT_INST_DEFINE(0, NULL, NULL, NULL, NULL, POST_KERNEL, CONFIG_KERNEL_INIT_PRIORITY_DEFAULT,
                        &api);
