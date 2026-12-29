/*
 * Copyright (c) 2026 ihiroky
 *
 * SPDX-License-Identifier: MIT
 *
 * Input processor: collects ball motion while a key is held and reports the
 * virtual fingers at a fixed rate.
 */

#define DT_DRV_COMPAT ihiroky_input_processor_virtual_touchpad

#include <drivers/input_processor.h>
#include <zephyr/dt-bindings/input/input-event-codes.h>
#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include <dt-bindings/virtual_touchpad/virtual_touchpad.h>
#include <virtual_touchpad/virtual_touchpad.h>

#include "gesture.h"
#include "params.h"
#include "usb_ptp.h"

LOG_MODULE_REGISTER(virtual_touchpad, CONFIG_ZMK_VIRTUAL_TOUCHPAD_LOG_LEVEL);

BUILD_ASSERT(DT_NUM_INST_STATUS_OKAY(DT_DRV_COMPAT) == 1, "Define one virtual touchpad");
BUILD_ASSERT(DT_INST_PROP(0, width) >= 6400 && DT_INST_PROP(0, width) <= INT16_MAX,
             "width is out of range");
BUILD_ASSERT(DT_INST_PROP(0, height) >= 3200 && DT_INST_PROP(0, height) <= INT16_MAX,
             "height is out of range");
BUILD_ASSERT(DT_INST_PROP(0, scale_percent) > 0 && DT_INST_PROP(0, scale_percent) <= 10000,
             "scale-percent is out of range");

BUILD_ASSERT(DT_INST_PROP(0, coast_speed) >= 0 && DT_INST_PROP(0, coast_speed) <= 2000,
             "coast-speed is out of range");

BUILD_ASSERT(DT_INST_PROP(0, zoom_counts) >= 50 && DT_INST_PROP(0, zoom_counts) <= 20000,
             "zoom-counts is out of range");

BUILD_ASSERT(DT_INST_PROP(0, swipe_scale_y_percent) > 0 &&
                 DT_INST_PROP(0, swipe_scale_y_percent) <= 1000,
             "swipe-scale-y-percent is out of range");

#define FRAME_INTERVAL K_MSEC(VTP_FRAME_MS)

#define DEFAULT_INT(name, member, min, max) .member = DT_INST_PROP(0, name),
#define DEFAULT_BOOL(name) .name = DT_INST_PROP(0, name),

/* Shared between the input thread, the behavior and the frame work. */
static struct k_spinlock lock;
static enum vtp_mode held_mode;
static enum vtp_mode pressed_mode; /* pressed since the last frame, even if released again */
static int32_t motion_x, motion_y; /* sensor counts */
static struct vtp_settle settle;
static struct vtp_params current_params = {
    .gesture.width = DT_INST_PROP(0, width),
    .gesture.height = DT_INST_PROP(0, height),
    VTP_INT_PARAMS(DEFAULT_INT)
    VTP_BOOL_PARAMS(DEFAULT_BOOL)
};

/* Used by the frame work only. */
static struct vtp_params params; /* of the current gesture */
static struct vtp_gesture gesture;
static struct vtp_frame frame;
static bool frame_unsent;
static int32_t remainder_x, remainder_y, remainder_zoom;

static K_THREAD_STACK_DEFINE(work_queue_stack, CONFIG_ZMK_VIRTUAL_TOUCHPAD_STACK_SIZE);
static struct k_work_q work_queue;

static void frame_tick(struct k_timer *timer);
static void frame_work_handler(struct k_work *work);
static K_WORK_DEFINE(frame_work, frame_work_handler);
static K_TIMER_DEFINE(frame_timer, frame_tick, NULL);

static void frame_tick(struct k_timer *timer) { k_work_submit_to_queue(&work_queue, &frame_work); }

struct vtp_params vtp_params_get(void) {
    struct vtp_params result;

    K_SPINLOCK(&lock) { result = current_params; }
    return result;
}

void vtp_params_set(const struct vtp_params *new_params) {
    K_SPINLOCK(&lock) { current_params = *new_params; }
}

static enum vtp_mode to_mode(uint32_t binding_mode) {
    switch (binding_mode) {
    case VTP_SCROLL:
        return VTP_MODE_SCROLL;
    case VTP_ZOOM:
        return VTP_MODE_ZOOM;
    case VTP_3F:
        return VTP_MODE_3F;
    case VTP_4F:
        return VTP_MODE_4F;
    default:
        return VTP_MODE_NONE;
    }
}

void virtual_touchpad_hold(uint32_t binding_mode) {
    enum vtp_mode mode = to_mode(binding_mode);
    bool start;

    if (mode == VTP_MODE_NONE) {
        return;
    }
    K_SPINLOCK(&lock) {
        start = held_mode == VTP_MODE_NONE;
        held_mode = pressed_mode = mode;
        motion_x = 0;
        motion_y = 0;
        vtp_settle_press(&settle);
    }
    if (start) {
        k_timer_start(&frame_timer, K_NO_WAIT, FRAME_INTERVAL);
    }
}

void virtual_touchpad_release(uint32_t binding_mode) {
    enum vtp_mode mode = to_mode(binding_mode);

    if (mode == VTP_MODE_NONE) {
        return;
    }
    K_SPINLOCK(&lock) {
        /* Another key may have taken over in the meantime. */
        if (held_mode == mode) {
            held_mode = VTP_MODE_NONE;
            vtp_settle_release(&settle, k_uptime_get_32());
        }
    }
}

static int32_t scale(int32_t counts, int32_t percent, bool invert, int32_t *remainder) {
    int32_t value = counts * percent * (invert ? -1 : 1) + *remainder;
    *remainder = value % 100;
    return value / 100;
}

/* Rolling the ball away, which counts down, moves the fingers apart. */
static int32_t scale_zoom(int32_t counts, int32_t zoom_counts, bool invert) {
    int64_t value = (int64_t)counts * VTP_ZOOM_DOUBLE * (invert ? 1 : -1) + remainder_zoom;
    remainder_zoom = value % zoom_counts;
    return value / zoom_counts;
}

static void frame_work_handler(struct k_work *work) {
    enum vtp_mode mode;
    int32_t x, y;

    if (!vtp_usb_ready()) {
        /* The host dropped the contacts together with the interface. */
        vtp_gesture_reset(&gesture);
        frame_unsent = false;
        K_SPINLOCK(&lock) {
            motion_x = 0;
            motion_y = 0;
            pressed_mode = VTP_MODE_NONE;
            if (held_mode == VTP_MODE_NONE) {
                k_timer_stop(&frame_timer);
            }
        }
        return;
    }

    if (frame_unsent) {
        frame_unsent = vtp_usb_send(&frame) != 0;
        return;
    }

    K_SPINLOCK(&lock) {
        /*
         * New values wait for the next key press. In the middle of a gesture a lower
         * scale would look like the ball slowing down, and start inertial scrolling.
         */
        if (pressed_mode != VTP_MODE_NONE || gesture.state == VTP_IDLE) {
            params = current_params;
            remainder_x = remainder_y = remainder_zoom = 0;
        }
        /* The wireless link may deliver a press together with its release. */
        mode = pressed_mode != VTP_MODE_NONE ? pressed_mode : held_mode;
        pressed_mode = VTP_MODE_NONE;
        x = motion_x;
        y = motion_y;
        motion_x = 0;
        motion_y = 0;
        /* Stop inside the lock, so that a new key press restarts the timer after this. */
        if (mode == VTP_MODE_NONE && gesture.state == VTP_IDLE) {
            k_timer_stop(&frame_timer);
        }
    }

    enum vtp_gesture_state previous = gesture.state;
    x = scale(x, params.scale_percent, params.invert_x, &remainder_x);
    if (mode == VTP_MODE_ZOOM) {
        y = scale_zoom(y, params.zoom_counts, params.invert_zoom);
    } else {
        int32_t percent = params.scale_percent;
        if (mode == VTP_MODE_3F || mode == VTP_MODE_4F) {
            percent = percent * params.swipe_scale_y_percent / 100;
        }
        y = scale(y, percent, params.invert_y, &remainder_y);
    }
    if (vtp_gesture_step(&gesture, &params.gesture, k_uptime_get_32(), mode, x, y, &frame)) {
        frame_unsent = vtp_usb_send(&frame) != 0;
    }
    if (gesture.state != previous) {
        LOG_DBG("state %d -> %d at %d,%d", previous, gesture.state, gesture.x, gesture.y);
    }
}

static int handle_event(const struct device *dev, struct input_event *event, uint32_t param1,
                        uint32_t param2, struct zmk_input_processor_state *state) {
    static bool capturing, dropping, in_report;

    if (event->type != INPUT_EV_REL || (event->code != INPUT_REL_X && event->code != INPUT_REL_Y)) {
        return ZMK_INPUT_PROC_CONTINUE;
    }

    /* X and Y arrive separately. Send both of a motion report the same way. */
    bool ready = in_report || vtp_usb_ready();
    K_SPINLOCK(&lock) {
        if (!in_report) {
            capturing = ready && held_mode != VTP_MODE_NONE;
            dropping = ready && held_mode == VTP_MODE_NONE &&
                       vtp_settle_drop(&settle, k_uptime_get_32(), current_params.settle_ms,
                                       current_params.settle_max_ms);
        }
        if (capturing) {
            vtp_settle_motion(&settle, k_uptime_get_32());
            if (event->code == INPUT_REL_X) {
                motion_x += event->value;
            } else {
                motion_y += event->value;
            }
        }
    }
    in_report = !event->sync;

    return capturing || dropping ? ZMK_INPUT_PROC_STOP : ZMK_INPUT_PROC_CONTINUE;
}

static const struct zmk_input_processor_driver_api api = {
    .handle_event = handle_event,
};

static int init(const struct device *dev) {
    k_work_queue_init(&work_queue);
    k_work_queue_start(&work_queue, work_queue_stack, K_THREAD_STACK_SIZEOF(work_queue_stack),
                       CONFIG_ZMK_VIRTUAL_TOUCHPAD_THREAD_PRIORITY,
                       &(struct k_work_queue_config){.name = "virtual_touchpad"});
    return 0;
}

DEVICE_DT_INST_DEFINE(0, init, NULL, NULL, NULL, POST_KERNEL, CONFIG_KERNEL_INIT_PRIORITY_DEFAULT,
                      &api);
