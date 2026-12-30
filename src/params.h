/*
 * Copyright (c) 2026 ihiroky
 *
 * SPDX-License-Identifier: MIT
 *
 * Parameters that can change at runtime. The devicetree holds the defaults.
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "gesture.h"

struct vtp_params {
    struct vtp_gesture_config gesture; /* width and height never change */
    int32_t scroll_scale_percent;
    int32_t swipe_scale_percent;
    int32_t zoom_counts;
    uint32_t settle_ms;
    uint32_t settle_max_ms;
    bool invert_x;
    bool invert_y;
    bool invert_zoom;
};

/* X(devicetree property and settings key, member of struct vtp_params, minimum, maximum) */
#define VTP_INT_PARAMS(X)                                                                          \
    X(scroll_scale_percent, scroll_scale_percent, 1, 10000)                                        \
    X(swipe_scale_percent, swipe_scale_percent, 1, 10000)                                          \
    X(zoom_counts, zoom_counts, 50, 20000)                                                         \
    X(start_threshold, gesture.start_threshold, 0, 10000)                                          \
    X(min_contact_ms, gesture.min_contact_ms, 0, 10000)                                            \
    X(settle_ms, settle_ms, 0, 10000)                                                              \
    X(settle_max_ms, settle_max_ms, 0, 60000)                                                      \
    X(coast_speed, gesture.coast_speed, 0, 2000)                                                   \
    X(coast_drop_percent, gesture.coast_drop_percent, 0, 100)                                      \
    X(coast_boost_percent, gesture.coast_boost_percent, 0, 1000)                                   \
    X(coast_stop, gesture.coast_stop, 0, 10000)                                                    \
    X(coast_ms, gesture.coast_ms, 0, 60000)                                                        \
    X(inertia_ms, gesture.inertia_ms, 0, 60000)

/* X(devicetree property, settings key and member of struct vtp_params) */
#define VTP_BOOL_PARAMS(X)                                                                         \
    X(invert_x)                                                                                    \
    X(invert_y)                                                                                    \
    X(invert_zoom)

/* Finger travel per sensor count for a mode, in percent of 0.01 mm. Zoom uses zoom_counts. */
static inline int32_t vtp_scale_percent(const struct vtp_params *params, enum vtp_mode mode) {
    return mode == VTP_MODE_3F || mode == VTP_MODE_4F ? params->swipe_scale_percent
                                                      : params->scroll_scale_percent;
}

struct vtp_params vtp_params_get(void);
/* Takes effect with the next key press. */
void vtp_params_set(const struct vtp_params *new_params);
