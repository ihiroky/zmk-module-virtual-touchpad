/*
 * Copyright (c) 2026 ihiroky
 *
 * SPDX-License-Identifier: MIT
 *
 * Registers the parameters with zmk-feature-custom-settings, which stores them
 * and lets Studio clients read and change them.
 */

#define DT_DRV_COMPAT ihiroky_input_processor_virtual_touchpad

#include <string.h>

#include <zephyr/devicetree.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>

#include <cormoran/zmk/custom_settings.h>
#include <zmk/event_manager.h>
#include <zmk/studio/custom.h>

#include "params.h"

#define SUBSYSTEM_ID "ihiroky__virtual_touchpad"

/*
 * The settings RPC addresses its values by Studio subsystem, so this one has to
 * exist even though it answers no requests of its own.
 */
static struct zmk_rpc_custom_subsystem_meta subsystem_meta = {
    ZMK_RPC_CUSTOM_SUBSYSTEM_UI_URLS(),
    .security = ZMK_STUDIO_RPC_HANDLER_UNSECURED,
};

static bool handle_request(const zmk_custom_CallRequest *request, pb_callback_t *response) {
    ARG_UNUSED(request);
    ARG_UNUSED(response);
    return false;
}

ZMK_RPC_CUSTOM_SUBSYSTEM(ihiroky__virtual_touchpad, &subsystem_meta, handle_request);

/* The defaults have to be valid settings as well. */
#define ASSERT_RANGE(name, member, min, max)                                                       \
    BUILD_ASSERT(DT_INST_PROP(0, name) >= (min) && DT_INST_PROP(0, name) <= (max),                 \
                 #name " is out of range");
VTP_INT_PARAMS(ASSERT_RANGE)

/* Reading works while Studio is locked, changing does not. */
#define DEFINE_SETTING(name, type, default_value, constraint)                                      \
    ZMK_CUSTOM_SETTING_DEFINE(setting_##name, SUBSYSTEM_ID, #name, type, default_value,            \
                              ZMK_CUSTOM_SETTING_CONFIDENTIALITY_RPC_PUBLIC,                       \
                              ZMK_CUSTOM_SETTING_PERMISSION_UNSECURE,                              \
                              ZMK_CUSTOM_SETTING_PERMISSION_SECURE, constraint);

#define DEFINE_INT(name, member, min, max)                                                         \
    DEFINE_SETTING(name, ZMK_CUSTOM_SETTING_VALUE_TYPE_INT32,                                      \
                   ZMK_CUSTOM_SETTING_VALUE_INT32(DT_INST_PROP(0, name)),                          \
                   ZMK_CUSTOM_SETTING_RANGE_INT32(min, max))

#define DEFINE_BOOL(name)                                                                          \
    DEFINE_SETTING(name, ZMK_CUSTOM_SETTING_VALUE_TYPE_BOOL,                                       \
                   ZMK_CUSTOM_SETTING_VALUE_BOOL(DT_INST_PROP(0, name)),                           \
                   ZMK_CUSTOM_SETTING_NO_CONSTRAINT)

VTP_INT_PARAMS(DEFINE_INT)
VTP_BOOL_PARAMS(DEFINE_BOOL)

#define READ_INT(name, member, min, max)                                                           \
    if (zmk_custom_setting_get_int32(&setting_##name, &number) == 0) {                             \
        params.member = number;                                                                    \
    }

#define READ_BOOL(name)                                                                            \
    if (zmk_custom_setting_get_bool(&setting_##name, &flag) == 0) {                                \
        params.name = flag;                                                                        \
    }

static void apply_settings(void) {
    /* Settings may change on more than one thread. The last one must not apply old values. */
    static K_MUTEX_DEFINE(apply_lock);
    int32_t number;
    bool flag;

    k_mutex_lock(&apply_lock, K_FOREVER);
    struct vtp_params params = vtp_params_get();
    VTP_INT_PARAMS(READ_INT)
    VTP_BOOL_PARAMS(READ_BOOL)
    vtp_params_set(&params);
    k_mutex_unlock(&apply_lock);
}

static int settings_listener(const zmk_event_t *event) {
    const struct zmk_custom_setting_changed *changed = as_zmk_custom_setting_changed(event);

    if (as_zmk_custom_settings_initialized(event) ||
        (changed && changed->setting &&
         strcmp(changed->setting->custom_subsystem_id, SUBSYSTEM_ID) == 0)) {
        apply_settings();
    }
    return ZMK_EV_EVENT_BUBBLE;
}

ZMK_LISTENER(virtual_touchpad_settings, settings_listener);
ZMK_SUBSCRIPTION(virtual_touchpad_settings, zmk_custom_settings_initialized);
ZMK_SUBSCRIPTION(virtual_touchpad_settings, zmk_custom_setting_changed);
