/*
 * Copyright (c) 2026 ihiroky
 *
 * SPDX-License-Identifier: MIT
 *
 * Runs in a native_sim firmware. Changes the parameters like a Studio client and
 * checks the values that the gestures use.
 */

#include <errno.h>
#include <string.h>

#include <posix_board_if.h>
#include <zephyr/kernel.h>
#include <zephyr/settings/settings.h>
#include <zephyr/sys/printk.h>

#include <cormoran/zmk/custom_settings.h>
#include <zmk/event_manager.h>
#include <zmk/studio/core.h>
#include <zmk/studio/custom.h>

#include <pb_decode.h>
#include <pb_encode.h>

#include <ihiroky/virtual_touchpad/virtual_touchpad.pb.h>

#include "params.h"

#define SUBSYSTEM "ihiroky__virtual_touchpad"
#define PREFIX "custom_settings/" SUBSYSTEM "/"

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            printk("studio test:%d: failed: %s\n", __LINE__, #cond);                               \
            posix_exit(1);                                                                         \
        }                                                                                          \
    } while (0)

/* Starts with what an earlier session stored: a value, one out of range, and one of a removed
 * parameter. */
static struct record {
    char name[64];
    int32_t value;
    size_t len; /* 0: deleted */
} stored[24] = {
    {PREFIX "coast_ms", 900, sizeof(int32_t)},
    {PREFIX "scroll_scale_percent", 0, sizeof(int32_t)},
    {PREFIX "scale_percent", 900, sizeof(int32_t)},
};
static int saves;
/* The write that fails, counted from 1, and the number of writes that fail from there. */
static int fail_at, fail_count;

static ssize_t read_record(void *arg, void *data, size_t len) {
    const struct record *record = arg;
    size_t size = MIN(len, record->len);
    memcpy(data, &record->value, size);
    return size;
}

static int load(struct settings_store *store, const struct settings_load_arg *arg) {
    for (size_t i = 0; i < ARRAY_SIZE(stored); i++) {
        if (stored[i].len) {
            settings_call_set_handler(stored[i].name, stored[i].len, read_record, &stored[i], arg);
        }
    }
    return 0;
}

static int save(struct settings_store *store, const char *name, const char *value, size_t len) {
    if (strncmp(name, PREFIX, strlen(PREFIX)) != 0) {
        return 0;
    }
    saves++;
    if (fail_at && saves >= fail_at && saves < fail_at + fail_count) {
        return -EIO;
    }
    for (size_t i = 0; i < ARRAY_SIZE(stored); i++) {
        if (stored[i].name[0] && strcmp(stored[i].name, name) != 0) {
            continue;
        }
        CHECK(strlen(name) < sizeof(stored[i].name) && len <= sizeof(stored[i].value));
        strcpy(stored[i].name, name);
        memcpy(&stored[i].value, value, len);
        stored[i].len = len;
        return 0;
    }
    return -ENOSPC;
}

int settings_backend_init(void) {
    static const struct settings_store_itf itf = {.csi_load = load, .csi_save = save};
    static struct settings_store store = {.cs_itf = &itf};

    settings_src_register(&store);
    settings_dst_register(&store);
    return 0;
}

static struct zmk_rpc_custom_subsystem *subsystem(const char *identifier, uint8_t *index) {
    *index = 0;
    STRUCT_SECTION_FOREACH(zmk_rpc_custom_subsystem, entry) {
        if (strcmp(entry->identifier, identifier) == 0) {
            return entry;
        }
        (*index)++;
    }
    return NULL;
}

/* Sends WriteSettingRequest for coast_stop, without saving. value must be below 128. */
static void write_coast_stop(uint8_t value) {
    static const char key[] = "coast_stop";
    uint8_t touchpad, settings;
    struct zmk_rpc_custom_subsystem *rpc = subsystem("cormoran_custom_settings", &settings);

    CHECK(rpc && subsystem(SUBSYSTEM, &touchpad));

    zmk_custom_CallRequest request = {.subsystem_index = settings};
    uint8_t head[] = {0x1a, 20, 0x0a, 14, 0x08, touchpad, 0x12, sizeof(key) - 1};
    uint8_t tail[] = {0x12, 2, 0x10, value};
    uint8_t *end = request.payload.bytes;
    memcpy(end, head, sizeof(head));
    memcpy(end += sizeof(head), key, sizeof(key) - 1);
    memcpy(end += sizeof(key) - 1, tail, sizeof(tail));
    request.payload.size = end + sizeof(tail) - request.payload.bytes;

    pb_callback_t response = {0};
    CHECK(rpc->handler(&request, &response));
}

typedef ihiroky_virtual_touchpad_Request Request;
typedef ihiroky_virtual_touchpad_Response Response;
typedef ihiroky_virtual_touchpad_Settings Settings;

/* Sends a request the way Studio does and decodes the answer. */
static Response call(Request req) {
    static uint8_t buffer[512];
    uint8_t index;
    struct zmk_rpc_custom_subsystem *rpc = subsystem(SUBSYSTEM, &index);
    zmk_custom_CallRequest request = {.subsystem_index = index};
    pb_ostream_t out = pb_ostream_from_buffer(request.payload.bytes, sizeof(request.payload.bytes));
    CHECK(pb_encode(&out, ihiroky_virtual_touchpad_Request_fields, &req));
    request.payload.size = out.bytes_written;

    zmk_custom_CallResponse response = {0};
    CHECK(rpc->handler(&request, &response.payload));
    pb_ostream_t encoded = pb_ostream_from_buffer(buffer, sizeof(buffer));
    const pb_field_iter_t field = {.tag = 1, .type = PB_LTYPE_BYTES};
    CHECK(response.payload.funcs.encode(&encoded, &field, &response.payload.arg));

    /* The payload is a length-delimited field. */
    pb_istream_t in = pb_istream_from_buffer(buffer, encoded.bytes_written);
    pb_wire_type_t wire;
    uint32_t tag;
    bool eof;
    Response resp = ihiroky_virtual_touchpad_Response_init_zero;
    CHECK(pb_decode_tag(&in, &wire, &tag, &eof) && wire == PB_WT_STRING);
    CHECK(pb_decode_ex(&in, ihiroky_virtual_touchpad_Response_fields, &resp, PB_DECODE_DELIMITED));
    return resp;
}

static ihiroky_virtual_touchpad_SettingsState state_of(Response resp) {
    CHECK(resp.which_response_type == ihiroky_virtual_touchpad_Response_settings_tag);
    CHECK(resp.response_type.settings.api_version == 1);
    return resp.response_type.settings;
}

static ihiroky_virtual_touchpad_SettingsState get(void) {
    return state_of(
        call((Request){.which_request_type = ihiroky_virtual_touchpad_Request_get_settings_tag}));
}

static Request apply_request(Settings values) {
    return (Request){
        .which_request_type = ihiroky_virtual_touchpad_Request_apply_tag,
        .request_type.apply = {.has_values = true, .values = values},
    };
}

static ihiroky_virtual_touchpad_ErrorCode error_of(Response resp) {
    CHECK(resp.which_response_type == ihiroky_virtual_touchpad_Response_error_tag);
    return resp.response_type.error.code;
}

#define ERROR(name) ihiroky_virtual_touchpad_ErrorCode_ERROR_CODE_##name
#define VALUES(...) ((Settings){__VA_ARGS__})
#define GIVE(name, value) .has_##name = true, .name = value

static void test_apply(void) {
    const Request discard = {.which_request_type = ihiroky_virtual_touchpad_Request_discard_tag};

    /* Start from the stored values. */
    zmk_studio_core_unlock();
    state_of(call(discard));
    const ihiroky_virtual_touchpad_SettingsState start = get();
    CHECK(!start.unsaved && start.values.coast_ms == 900 && start.values.zoom_counts == 400);
    CHECK(start.defaults.coast_ms != 900 && start.values.invert_x && !start.values.invert_y);

    /* Reading works while Studio is locked, changing does not. */
    zmk_studio_core_lock();
    CHECK(get().revision == start.revision);
    CHECK(error_of(call(apply_request(VALUES(GIVE(zoom_counts, 500))))) == ERROR(LOCKED));
    CHECK(error_of(call(discard)) == ERROR(LOCKED));
    zmk_studio_core_unlock();
    CHECK(error_of(call((Request){0})) == ERROR(UNSUPPORTED));

    /* One bad value, and nothing changes. */
    saves = 0;
#define CHECK_RANGE(name, member, min, max)                                                        \
    CHECK(error_of(call(apply_request(VALUES(GIVE(name, max + 1), GIVE(invert_y, true))))) ==      \
          ERROR(INVALID_ARGUMENT));                                                                \
    CHECK(error_of(call(apply_request(VALUES(GIVE(name, (uint32_t)min - 1),                        \
                                             GIVE(invert_y, true))))) == ERROR(INVALID_ARGUMENT));
    VTP_INT_PARAMS(CHECK_RANGE)
    CHECK(saves == 0 && get().revision == start.revision);

    /* Values that are not given stay, and so do equal ones, without a write. */
    CHECK(state_of(call(apply_request(VALUES(GIVE(zoom_counts, 400))))).revision == start.revision);
    CHECK(saves == 0);
    Request request = apply_request(VALUES(GIVE(zoom_counts, 500), GIVE(invert_x, false)));
    request.request_type.apply.has_expected_revision = true;
    request.request_type.apply.expected_revision = start.revision;
    ihiroky_virtual_touchpad_SettingsState changed = state_of(call(request));
    CHECK(saves == 2 && !changed.unsaved && changed.revision != start.revision);
    CHECK(changed.values.zoom_counts == 500 && !changed.values.invert_x);
    CHECK(changed.values.coast_ms == 900 && changed.revision == get().revision);
    CHECK(vtp_params_get().zoom_counts == 500 && !vtp_params_get().invert_x);

    /* The revision is old now. */
    CHECK(error_of(call(request)) == ERROR(CONFLICT));

    /* Every field reaches its own member. */
#define MAX_PB(name, member, min, max) GIVE(name, max),
#define TRUE_PB(name) GIVE(name, true),
    state_of(call(apply_request(VALUES(VTP_INT_PARAMS(MAX_PB) VTP_BOOL_PARAMS(TRUE_PB)))));
    struct vtp_params params = vtp_params_get();
#define CHECK_MAX(name, member, min, max) CHECK(params.member == max);
#define CHECK_TRUE(name) CHECK(params.name);
    VTP_INT_PARAMS(CHECK_MAX)
    VTP_BOOL_PARAMS(CHECK_TRUE)

    /* Another client's unsaved change is neither stored nor lost. */
    const struct zmk_custom_setting *stop = zmk_custom_setting_find(SUBSYSTEM, "coast_stop");
    CHECK(zmk_custom_setting_set_int32(stop, 7, ZMK_CUSTOM_SETTING_WRITE_MODE_MEMORY) == 0);
    CHECK(get().unsaved);
    saves = 0;
    CHECK(error_of(call(apply_request(VALUES(GIVE(zoom_counts, 600))))) == ERROR(UNSAVED_CHANGES));
    CHECK(saves == 0 && vtp_params_get().gesture.coast_stop == 7);
}

static void test_store_failure(void) {
    const Request discard = {.which_request_type = ihiroky_virtual_touchpad_Request_discard_tag};
    const Request change = apply_request(
        VALUES(GIVE(zoom_counts, 700), GIVE(coast_ms, 800), GIVE(invert_zoom, false)));
    const ihiroky_virtual_touchpad_SettingsState start = state_of(call(discard));
    CHECK(!start.unsaved && start.values.zoom_counts == 20000 && start.values.coast_ms == 60000);

    /* Whichever write fails, the earlier ones are undone. */
    for (int i = 1; i <= 3; i++) {
        saves = 0;
        fail_at = i;
        fail_count = 1;
        CHECK(error_of(call(change)) == ERROR(STORAGE_FAILED));
        CHECK(saves == i + i - 1);
        CHECK(!get().unsaved && get().revision == start.revision);
        CHECK(vtp_params_get().zoom_counts == 20000 && vtp_params_get().invert_zoom);
        /* The store agrees. */
        CHECK(zmk_custom_setting_discard(zmk_custom_setting_find(SUBSYSTEM, "zoom_counts")) == 0);
        CHECK(get().revision == start.revision);
    }

    /* Undoing fails as well. */
    saves = 0;
    fail_at = 2;
    fail_count = 2;
    CHECK(error_of(call(change)) == ERROR(STATE_UNKNOWN));
    fail_at = 0;
    CHECK(get().values.zoom_counts == 700 && !get().unsaved);
}

static void test(struct k_work *work) {
    const struct zmk_custom_setting *zoom = zmk_custom_setting_find(SUBSYSTEM, "zoom_counts");
    const struct zmk_custom_setting *invert = zmk_custom_setting_find(SUBSYSTEM, "invert_x");
    const enum zmk_custom_setting_write_mode memory = ZMK_CUSTOM_SETTING_WRITE_MODE_MEMORY;
    CHECK(zoom && invert);

    /* Stored values replace the ones from the devicetree, unless they are out of range. */
    struct vtp_params params = vtp_params_get();
    CHECK(params.gesture.coast_ms == 900);
    CHECK(params.scroll_scale_percent == 400 && params.swipe_scale_percent == 800);
    CHECK(params.zoom_counts == 400);
    CHECK(params.invert_x && !params.invert_y && !params.invert_zoom);
    CHECK(params.gesture.width == 10160 && params.gesture.height == 6985);

    /* Every parameter has a setting, and it reaches its own member. */
#define SET_INT(name, member, min, max)                                                            \
    CHECK(zmk_custom_setting_set_int32(zmk_custom_setting_find(SUBSYSTEM, #name), max, memory) ==  \
          0);                                                                                      \
    CHECK(vtp_params_get().member == max);                                                         \
    CHECK(zmk_custom_setting_set_int32(zmk_custom_setting_find(SUBSYSTEM, #name), max + 1,         \
                                       memory) < 0);                                               \
    CHECK(zmk_custom_setting_set_int32(zmk_custom_setting_find(SUBSYSTEM, #name), min - 1,         \
                                       memory) < 0);                                               \
    CHECK(vtp_params_get().member == max);
    VTP_INT_PARAMS(SET_INT)
#define SET_BOOL(name)                                                                             \
    CHECK(zmk_custom_setting_set_bool(zmk_custom_setting_find(SUBSYSTEM, #name), !params.name,     \
                                      memory) == 0);                                               \
    CHECK(vtp_params_get().name == !params.name);
    VTP_BOOL_PARAMS(SET_BOOL)
    CHECK(saves == 0);

    /* Save, then go back to the devicetree. */
    CHECK(zmk_custom_setting_save(zoom) == 0 && saves == 1);
    CHECK(zmk_custom_setting_reset(zoom) == 0 && vtp_params_get().zoom_counts == 400);
    CHECK(zmk_custom_setting_reset(invert) == 0 && vtp_params_get().invert_x);

    /* Discarding returns to the stored value. */
    CHECK(zmk_custom_setting_discard(zmk_custom_setting_find(SUBSYSTEM, "coast_ms")) == 0);
    CHECK(vtp_params_get().gesture.coast_ms == 900);

    /* Over RPC, changes need an unlocked Studio. */
    int32_t before = vtp_params_get().gesture.coast_stop;
    zmk_studio_core_lock();
    write_coast_stop(42);
    CHECK(vtp_params_get().gesture.coast_stop == before);
    zmk_studio_core_unlock();
    write_coast_stop(42);
    CHECK(vtp_params_get().gesture.coast_stop == 42);

    test_apply();
    test_store_failure();

    printk("studio test: ok\n");
    posix_exit(0);
}

static K_WORK_DEFINE(test_work, test);

/* Runs once the other listeners have seen the event. */
static int start(const zmk_event_t *event) {
    k_work_submit(&test_work);
    return ZMK_EV_EVENT_BUBBLE;
}

ZMK_LISTENER(virtual_touchpad_studio_test, start);
ZMK_SUBSCRIPTION(virtual_touchpad_studio_test, zmk_custom_settings_initialized);
