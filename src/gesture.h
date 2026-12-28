/*
 * Copyright (c) 2026 ihiroky
 *
 * SPDX-License-Identifier: MIT
 *
 * Virtual finger state machine. It has no Zephyr dependency, so that the tests
 * can run on the build host. Lengths are in 0.01 mm, times in ms.
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#define VTP_MAX_CONTACTS 5
#define VTP_FRAME_MS 8
#define VTP_SPEED_FRAMES 12
/* Zoom motion that doubles the distance of the fingers. */
#define VTP_ZOOM_DOUBLE 65536

struct vtp_gesture_config {
    int32_t width;
    int32_t height;
    int32_t start_threshold;
    uint32_t min_contact_ms;
    uint32_t inertia_ms;
    uint32_t coast_ms;          /* stop the inertia after this time; 0 leaves it to the host */
    int32_t coast_speed;        /* mm/s; 0 disables coasting while the key is held */
    int32_t coast_drop_percent; /* coast below this part of the top speed */
    int32_t coast_boost_percent; /* speed handed to the host, of the top speed */
    int32_t coast_stop;          /* motion within the speed window that ends coasting */
};

/* What the held key turns ball motion into. */
enum vtp_mode {
    VTP_MODE_NONE, /* no key held */
    VTP_MODE_SCROLL,
    VTP_MODE_ZOOM,
    VTP_MODE_3F, /* three-finger swipe or tap */
    VTP_MODE_4F, /* four-finger swipe or tap */
};

enum vtp_gesture_state {
    VTP_IDLE,     /* no key held, no contact */
    VTP_ARMED,    /* key held, waiting for motion */
    VTP_TOUCHING, /* key held, contacts down */
    VTP_LIFTED,   /* key held, contacts up to return from the pad's edge */
    VTP_CARRYING, /* key held, contacts move on at the top speed for a moment */
    VTP_COASTING, /* contacts up while the host scrolls by inertia */
    VTP_HOLDING,  /* key released, contacts kept down to avoid a tap */
    VTP_RESTING,  /* contacts at rest before the lift, so that a zoom ends without a fling */
    VTP_TAPPING,  /* key released early without motion, contacts down for a tap */
};

struct vtp_gesture {
    enum vtp_gesture_state state;
    enum vtp_mode mode; /* of the current or the last gesture */
    int32_t x, y;             /* center of the contacts */
    int32_t spread;           /* zoom: distance of the contacts, see spread_length() */
    int32_t pending_x, pending_y;
    int32_t travel;
    uint32_t armed_at;
    bool may_tap;             /* no contact since the key was pressed */
    uint32_t touched_at;
    uint32_t lifted_at;

    /* Ball speed, as finger travel over the last VTP_SPEED_FRAMES frames */
    int32_t steps[VTP_SPEED_FRAMES];
    int32_t steps_x[VTP_SPEED_FRAMES], steps_y[VTP_SPEED_FRAMES];
    int32_t sum_x, sum_y;
    int32_t carry_x, carry_y;
    uint8_t carry_frames;
    uint8_t rest_frames;
    uint8_t step_index;
    int32_t speed, previous_speeds[2];
    int32_t top_speed, low_speed;
    int32_t checked_speed;
    uint32_t checked_at;
    bool released;            /* the key was released while coasting */
    bool may_coast;           /* the host may still be scrolling by inertia */
};

struct vtp_frame {
    uint8_t count;
    bool tip;
    uint16_t x[VTP_MAX_CONTACTS];
    uint16_t y[VTP_MAX_CONTACTS];
};

/*
 * After the key is released the ball often keeps rolling. That motion must not
 * move the cursor, which would interrupt the inertial scrolling of the host.
 */
struct vtp_settle {
    bool moved;    /* the ball moved while the key was held */
    bool settling; /* the key was released, the ball has not come to rest yet */
    uint32_t moved_at;
    uint32_t released_at;
};

void vtp_settle_press(struct vtp_settle *s);
void vtp_settle_release(struct vtp_settle *s, uint32_t now);
/* Call for motion while the key is held. */
void vtp_settle_motion(struct vtp_settle *s, uint32_t now);
/* Call for motion while no key is held. Returns true if it must be dropped. */
bool vtp_settle_drop(struct vtp_settle *s, uint32_t now, uint32_t rest_ms, uint32_t max_ms);

void vtp_gesture_reset(struct vtp_gesture *g);

/*
 * Advance by one frame. mode is the one of the held key.
 * Returns true if *frame must be reported.
 *
 * To scroll or swipe, dx and dy are the finger travel in 0.01 mm. To zoom, dx is
 * ignored and dy is in units of VTP_ZOOM_DOUBLE; positive values move the fingers apart.
 */
bool vtp_gesture_step(struct vtp_gesture *g, const struct vtp_gesture_config *cfg, uint32_t now,
                      enum vtp_mode mode, int32_t dx, int32_t dy, struct vtp_frame *frame);
