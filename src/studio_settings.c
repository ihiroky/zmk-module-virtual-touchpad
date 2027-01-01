/*
 * Copyright (c) 2026 ihiroky
 *
 * SPDX-License-Identifier: MIT
 *
 * Registers the parameters with zmk-feature-custom-settings, which stores them,
 * and answers the Studio requests that read and change them together.
 */

#define DT_DRV_COMPAT ihiroky_input_processor_virtual_touchpad

#include <stdio.h>
#include <string.h>

#include <pb_decode.h>
#include <zephyr/devicetree.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/crc.h>
#include <zephyr/sys/util.h>

#include <cormoran/zmk/custom_settings.h>
#include <zmk/event_manager.h>
#include <zmk/studio/core.h>
#include <zmk/studio/custom.h>

#include <ihiroky/virtual_touchpad/virtual_touchpad.pb.h>

#include "params.h"

LOG_MODULE_DECLARE(virtual_touchpad, CONFIG_ZMK_VIRTUAL_TOUCHPAD_LOG_LEVEL);

#define SUBSYSTEM_ID "ihiroky__virtual_touchpad"

static bool handle_request(const zmk_custom_CallRequest *request, pb_callback_t *encode_response);

/* Reading works while Studio is locked. The handler checks the lock for changes. */
static struct zmk_rpc_custom_subsystem_meta subsystem_meta = {
    ZMK_RPC_CUSTOM_SUBSYSTEM_UI_URLS(),
    .security = ZMK_STUDIO_RPC_HANDLER_UNSECURED,
};

ZMK_RPC_CUSTOM_SUBSYSTEM(ihiroky__virtual_touchpad, &subsystem_meta, handle_request);
ZMK_RPC_CUSTOM_SUBSYSTEM_RESPONSE_BUFFER(ihiroky__virtual_touchpad,
                                         ihiroky_virtual_touchpad_Response);

BUILD_ASSERT(ihiroky_virtual_touchpad_Request_size <=
                 CONFIG_ZMK_STUDIO_RPC_CUSTOM_SUBSYSTEM_REQUEST_PAYLOAD_MAX_BYTES,
             "The largest request must fit the Studio custom request payload");

#define API_VERSION 1

/* The defaults have to be valid settings as well. */
#define ASSERT_RANGE(name, member, min, max)                                                       \
    BUILD_ASSERT(DT_INST_PROP(0, name) >= (min) && DT_INST_PROP(0, name) <= (max),                 \
                 #name " is out of range");
VTP_INT_PARAMS(ASSERT_RANGE)

/* The same holds for clients that use the RPC of zmk-feature-custom-settings. */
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

#define INT_INDEX(name, member, min, max) INDEX_##name,
#define BOOL_INDEX(name) INDEX_##name,
enum {
    VTP_INT_PARAMS(INT_INDEX)
    /* The flags come after the numbers. */
    INT_COUNT,
    LAST_INT = INT_COUNT - 1,
    VTP_BOOL_PARAMS(BOOL_INDEX) SETTING_COUNT,
};

#define INT_SETTING(name, member, min, max) &setting_##name,
#define BOOL_SETTING(name) &setting_##name,
static const struct zmk_custom_setting *const settings[] = {VTP_INT_PARAMS(INT_SETTING)
                                                                VTP_BOOL_PARAMS(BOOL_SETTING)};

static void set_error(ihiroky_virtual_touchpad_Response *resp,
                      ihiroky_virtual_touchpad_ErrorCode code, const char *message) {
    resp->which_response_type = ihiroky_virtual_touchpad_Response_error_tag;
    resp->response_type.error = (ihiroky_virtual_touchpad_ErrorResponse){.code = code};
    snprintf(resp->response_type.error.message, sizeof(resp->response_type.error.message), "%s",
             message);
}

static struct zmk_custom_setting_value to_setting_value(size_t index, uint32_t value) {
    if (index >= INT_COUNT) {
        return (struct zmk_custom_setting_value)ZMK_CUSTOM_SETTING_VALUE_BOOL(value != 0);
    }
    return (struct zmk_custom_setting_value)ZMK_CUSTOM_SETTING_VALUE_INT32((int32_t)value);
}

static int read_values(bool defaults, uint32_t values[SETTING_COUNT]) {
    for (size_t i = 0; i < SETTING_COUNT; i++) {
        struct zmk_custom_setting_value value;
        int ret = defaults ? zmk_custom_setting_read_default(settings[i], &value)
                           : zmk_custom_setting_read(settings[i], &value);
        if (ret < 0) {
            return ret;
        }
        values[i] = value.type == ZMK_CUSTOM_SETTING_VALUE_TYPE_BOOL ? value.bool_value
                                                                     : (uint32_t)value.int32_value;
    }
    return 0;
}

static ihiroky_virtual_touchpad_Settings to_pb(const uint32_t values[SETTING_COUNT]) {
#define INT_TO_PB(name, member, min, max) .has_##name = true, .name = values[INDEX_##name],
#define BOOL_TO_PB(name) .has_##name = true, .name = values[INDEX_##name],
    return (ihiroky_virtual_touchpad_Settings){VTP_INT_PARAMS(INT_TO_PB)
                                                   VTP_BOOL_PARAMS(BOOL_TO_PB)};
}

/* Overwrites the given values. */
static void merge_pb(const ihiroky_virtual_touchpad_Settings *given,
                     uint32_t values[SETTING_COUNT]) {
#define BOOL_FROM_PB(name)                                                                         \
    if (given->has_##name) {                                                                       \
        values[INDEX_##name] = given->name;                                                        \
    }
#define INT_FROM_PB(name, member, min, max) BOOL_FROM_PB(name)
    VTP_INT_PARAMS(INT_FROM_PB)
    VTP_BOOL_PARAMS(BOOL_FROM_PB)
}

static uint32_t revision_of(const uint32_t values[SETTING_COUNT]) {
    uint32_t crc = 0;
    for (size_t i = 0; i < SETTING_COUNT; i++) {
        uint8_t bytes[sizeof(uint32_t)];
        sys_put_le32(values[i], bytes);
        crc = crc32_ieee_update(crc, bytes, sizeof(bytes));
    }
    return crc;
}

static bool describe(ihiroky_virtual_touchpad_Response *resp) {
    uint32_t values[SETTING_COUNT];
    uint32_t defaults[SETTING_COUNT];
    if (read_values(false, values) < 0 || read_values(true, defaults) < 0) {
        return false;
    }

    resp->which_response_type = ihiroky_virtual_touchpad_Response_settings_tag;
    ihiroky_virtual_touchpad_SettingsState *state = &resp->response_type.settings;
    *state = (ihiroky_virtual_touchpad_SettingsState){
        .api_version = API_VERSION,
        .has_values = true,
        .values = to_pb(values),
        .has_defaults = true,
        .defaults = to_pb(defaults),
        .revision = revision_of(values),
    };
    for (size_t i = 0; i < SETTING_COUNT; i++) {
        state->unsaved |= zmk_custom_setting_has_unsaved_value(settings[i]);
    }
    return true;
}

static int store(size_t index, uint32_t value) {
    const struct zmk_custom_setting_value stored = to_setting_value(index, value);
    int ret =
        zmk_custom_setting_write(settings[index], &stored, ZMK_CUSTOM_SETTING_WRITE_MODE_PERSIST);
    if (ret < 0) {
        /* The write leaves the new value in RAM. */
        zmk_custom_setting_discard(settings[index]);
    }
    return ret;
}

/* Returns ERROR_CODE_UNSPECIFIED on success. */
static ihiroky_virtual_touchpad_ErrorCode store_all(const uint32_t old[SETTING_COUNT],
                                                    const uint32_t new[SETTING_COUNT]) {
    for (size_t i = 0; i < SETTING_COUNT; i++) {
        if (old[i] == new[i] || store(i, new[i]) == 0) {
            continue;
        }
        ihiroky_virtual_touchpad_ErrorCode code =
            ihiroky_virtual_touchpad_ErrorCode_ERROR_CODE_STORAGE_FAILED;
        while (i-- > 0) {
            if (old[i] != new[i] && store(i, old[i]) < 0) {
                code = ihiroky_virtual_touchpad_ErrorCode_ERROR_CODE_STATE_UNKNOWN;
            }
        }
        return code;
    }
    return ihiroky_virtual_touchpad_ErrorCode_ERROR_CODE_UNSPECIFIED;
}

static void handle_apply(const ihiroky_virtual_touchpad_ApplyRequest *req,
                         ihiroky_virtual_touchpad_Response *resp) {
    uint32_t old[SETTING_COUNT];
    /* This is also the answer if nothing has to change. */
    if (read_values(false, old) < 0 || !describe(resp)) {
        set_error(resp, ihiroky_virtual_touchpad_ErrorCode_ERROR_CODE_UNSPECIFIED,
                  "Failed to read the settings");
        return;
    }

    uint32_t new[SETTING_COUNT];
    memcpy(new, old, sizeof(new));
    if (req->has_values) {
        merge_pb(&req->values, new);
    }
    for (size_t i = 0; i < SETTING_COUNT; i++) {
        const struct zmk_custom_setting_value value = to_setting_value(i, new[i]);
        if (zmk_custom_setting_validate(settings[i], &value) < 0) {
            set_error(resp, ihiroky_virtual_touchpad_ErrorCode_ERROR_CODE_INVALID_ARGUMENT,
                      "A value is out of range");
            return;
        }
    }
    if (resp->response_type.settings.unsaved) {
        set_error(resp, ihiroky_virtual_touchpad_ErrorCode_ERROR_CODE_UNSAVED_CHANGES,
                  "Save or discard the unsaved changes first");
        return;
    }
    if (req->has_expected_revision &&
        req->expected_revision != resp->response_type.settings.revision) {
        set_error(resp, ihiroky_virtual_touchpad_ErrorCode_ERROR_CODE_CONFLICT,
                  "The settings changed since they were read");
        return;
    }

    /* The answer has the new values, so clients need no notification for each one. */
    zmk_custom_settings_notify_suppress_begin();
    const ihiroky_virtual_touchpad_ErrorCode code = store_all(old, new);
    zmk_custom_settings_notify_suppress_end();

    if (code == ihiroky_virtual_touchpad_ErrorCode_ERROR_CODE_STORAGE_FAILED) {
        set_error(resp, code, "Failed to store the settings");
    } else if (code == ihiroky_virtual_touchpad_ErrorCode_ERROR_CODE_STATE_UNKNOWN) {
        set_error(resp, code, "Only some of the settings were stored");
    } else if (!describe(resp)) {
        set_error(resp, ihiroky_virtual_touchpad_ErrorCode_ERROR_CODE_STATE_UNKNOWN,
                  "Failed to read the stored settings");
    }
}

static void handle_discard(ihiroky_virtual_touchpad_Response *resp) {
    bool failed = false;
    zmk_custom_settings_notify_suppress_begin();
    for (size_t i = 0; i < SETTING_COUNT; i++) {
        if (zmk_custom_setting_has_unsaved_value(settings[i])) {
            failed |= zmk_custom_setting_discard(settings[i]) < 0;
        }
    }
    zmk_custom_settings_notify_suppress_end();
    if (failed || !describe(resp)) {
        set_error(resp, ihiroky_virtual_touchpad_ErrorCode_ERROR_CODE_STATE_UNKNOWN,
                  "Failed to read the stored settings");
    }
}

static bool handle_request(const zmk_custom_CallRequest *request, pb_callback_t *encode_response) {
    ihiroky_virtual_touchpad_Response *resp = ZMK_RPC_CUSTOM_SUBSYSTEM_RESPONSE_BUFFER_ALLOCATE(
        ihiroky__virtual_touchpad, encode_response);
    ihiroky_virtual_touchpad_Request req = ihiroky_virtual_touchpad_Request_init_zero;
    pb_istream_t stream = pb_istream_from_buffer(request->payload.bytes, request->payload.size);

    if (!pb_decode(&stream, ihiroky_virtual_touchpad_Request_fields, &req)) {
        set_error(resp, ihiroky_virtual_touchpad_ErrorCode_ERROR_CODE_INVALID_ARGUMENT,
                  "Failed to decode request");
        return true;
    }
    if (req.which_request_type == ihiroky_virtual_touchpad_Request_get_settings_tag) {
        if (!describe(resp)) {
            set_error(resp, ihiroky_virtual_touchpad_ErrorCode_ERROR_CODE_UNSPECIFIED,
                      "Failed to read the settings");
        }
        return true;
    }
    if (zmk_studio_core_get_lock_state() != ZMK_STUDIO_CORE_LOCK_STATE_UNLOCKED) {
        set_error(resp, ihiroky_virtual_touchpad_ErrorCode_ERROR_CODE_LOCKED,
                  "Studio must be unlocked to change the settings");
        return true;
    }

    switch (req.which_request_type) {
    case ihiroky_virtual_touchpad_Request_apply_tag:
        handle_apply(&req.request_type.apply, resp);
        break;
    case ihiroky_virtual_touchpad_Request_discard_tag:
        handle_discard(resp);
        break;
    default:
        set_error(resp, ihiroky_virtual_touchpad_ErrorCode_ERROR_CODE_UNSUPPORTED,
                  "Unsupported request");
    }
    return true;
}
