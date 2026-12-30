/*
 * Copyright (c) 2026 ihiroky
 *
 * SPDX-License-Identifier: MIT
 *
 * Runs in a native_sim firmware. Changes the parameters like a Studio client and
 * checks the values that the gestures use.
 */

#include <string.h>

#include <posix_board_if.h>
#include <zephyr/kernel.h>
#include <zephyr/settings/settings.h>
#include <zephyr/sys/printk.h>

#include <cormoran/zmk/custom_settings.h>
#include <zmk/event_manager.h>
#include <zmk/studio/core.h>
#include <zmk/studio/custom.h>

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

/* What an earlier session stored: a value, one out of range, and one of a removed parameter. */
static const struct record {
    const char *name;
    int32_t value;
} stored[] = {
    {PREFIX "coast_ms", 900},
    {PREFIX "scroll_scale_percent", 0},
    {PREFIX "scale_percent", 900},
};
static int saves;

static ssize_t read_record(void *arg, void *data, size_t len) {
    size_t size = MIN(len, sizeof(int32_t));
    memcpy(data, &((const struct record *)arg)->value, size);
    return size;
}

static int load(struct settings_store *store, const struct settings_load_arg *arg) {
    for (size_t i = 0; i < ARRAY_SIZE(stored); i++) {
        settings_call_set_handler(stored[i].name, sizeof(int32_t), read_record, (void *)&stored[i],
                                  arg);
    }
    return 0;
}

static int save(struct settings_store *store, const char *name, const char *value, size_t len) {
    saves += strncmp(name, PREFIX, strlen(PREFIX)) == 0;
    return 0;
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
    CHECK(zmk_custom_setting_set_bool(zmk_custom_setting_find(SUBSYSTEM, #name),                   \
                                      !params.name, memory) == 0);                                 \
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
