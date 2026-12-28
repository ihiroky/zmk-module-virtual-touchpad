/*
 * Copyright (c) 2026 ihiroky
 *
 * SPDX-License-Identifier: MIT
 */

#include "gesture.h"

#include <stdlib.h>
#include <string.h>

#define FINGER_SPACING 1800
/* Windows may ignore touches that start at the edge of the pad. */
#define EDGE_MARGIN 800
/* Room to reverse the direction right after touching down. */
#define REVERSE_ROOM 800
/* A touch that moved this far cannot be taken for a tap. */
#define TAP_TRAVEL 500
/* Motion needed before a swipe touches down: more than a wobble, which must not prevent a tap. */
#define SWIPE_START 100
/* Releasing the key within this time without motion taps. */
#define TAP_PRESS_MS 200
/* Contact time of a tap. */
#define TAP_CONTACT_MS 50

/*
 * The ball of a small trackball stops soon after the push. Moving on at the top
 * speed for this many frames gives the host a clear speed to continue with.
 */
#define CARRY_FRAMES 6
/* A ball that keeps its speed over this time is driven by hand. */
#define DRIVEN_MS 150
/* Slower motion that goes on this long is meant to scroll. */
#define SLOW_DRIVEN_MS 1000

/* Distance of the fingers while zooming. */
#define ZOOM_MIN_SPREAD 1500
#define ZOOM_MAX_SPREAD 15000
/* Room to reverse the direction right after touching down. */
#define ZOOM_REVERSE_ROOM (VTP_ZOOM_DOUBLE / 4)
/*
 * Zooming in starts at 50 mm. The closer the fingers are, the less each of them
 * moves; from 30 mm libinput takes a slow pinch for scrolling.
 */
#define ZOOM_IN_START (VTP_ZOOM_DOUBLE * 174 / 100)
/* Zoom motion needed before the fingers touch down: more than a wobble. */
#define ZOOM_START (VTP_ZOOM_DOUBLE / 256)
/* Frames without motion before the lift. */
#define ZOOM_REST_FRAMES 3

static int32_t clamp(int32_t value, int32_t min, int32_t max) {
    return value < min ? min : value > max ? max : value;
}

static const struct {
    uint8_t fingers;
    /*
     * A swipe moves like a scroll, but the host does not continue it by inertia.
     * The fingers only touch down when the ball moves, or to tap.
     */
    bool swipe;
} modes[] = {
    [VTP_MODE_SCROLL] = {.fingers = 2},
    [VTP_MODE_ZOOM] = {.fingers = 2},
    [VTP_MODE_3F] = {.fingers = 3, .swipe = true},
    [VTP_MODE_4F] = {.fingers = 4, .swipe = true},
};

/* On a small pad the fingers move together, to keep half of the width to move in. */
static int32_t finger_spacing(const struct vtp_gesture *g, const struct vtp_gesture_config *cfg) {
    int32_t spacing = (cfg->width - 2 * EDGE_MARGIN) / 2 / (modes[g->mode].fingers - 1);
    return spacing < FINGER_SPACING ? spacing : FINGER_SPACING;
}

static int32_t min_x(const struct vtp_gesture *g, const struct vtp_gesture_config *cfg) {
    return EDGE_MARGIN + (modes[g->mode].fingers - 1) * finger_spacing(g, cfg) / 2;
}

static int32_t max_x(const struct vtp_gesture *g, const struct vtp_gesture_config *cfg) {
    return cfg->width - min_x(g, cfg);
}

static int32_t max_y(const struct vtp_gesture_config *cfg) { return cfg->height - EDGE_MARGIN; }

/*
 * The zoom factor is the ratio of the finger distances, so g->spread holds the
 * logarithm: equal steps zoom by equal factors, and motion back and forth
 * cancels out. Returns ZOOM_MIN_SPREAD * 2^(spread / VTP_ZOOM_DOUBLE).
 */
static int32_t spread_length(int32_t spread) {
    /* 2^(i / 16) * 2^14 */
    static const uint16_t powers[] = {16384, 17109, 17867, 18658, 19484, 20347, 21247, 22188, 23170,
                                      24196, 25268, 26386, 27554, 28774, 30048, 31379, 32768};
    int32_t part = spread % VTP_ZOOM_DOUBLE;
    int32_t i = part / 4096, rest = part % 4096;
    int64_t power = (int64_t)powers[i] * 4096 + (powers[i + 1] - powers[i]) * rest; /* 2^26 = 1 */
    return ((ZOOM_MIN_SPREAD * power << (spread / VTP_ZOOM_DOUBLE)) + (1 << 25)) >> 26;
}

/* The largest spread that fits on the pad. */
static int32_t max_spread(const struct vtp_gesture_config *cfg) {
    int32_t room = cfg->width - 2 * EDGE_MARGIN;
    int32_t length = room < ZOOM_MAX_SPREAD ? room : ZOOM_MAX_SPREAD;
    int32_t low = 0, high = 4 * VTP_ZOOM_DOUBLE;
    while (high - low > 1) {
        int32_t middle = (low + high) / 2;
        if (spread_length(middle) <= length) {
            low = middle;
        } else {
            high = middle;
        }
    }
    return low;
}

static void make_frame(const struct vtp_gesture *g, const struct vtp_gesture_config *cfg, bool tip,
                       struct vtp_frame *frame) {
    memset(frame, 0, sizeof(*frame));
    frame->count = modes[g->mode].fingers;
    frame->tip = tip;
    int32_t spacing =
        g->mode == VTP_MODE_ZOOM ? spread_length(g->spread) : finger_spacing(g, cfg);
    int32_t left = g->x - (frame->count - 1) * spacing / 2;
    for (int i = 0; i < frame->count; i++) {
        frame->x[i] = left + i * spacing;
        frame->y[i] = g->y;
    }
}

/*
 * A late burst distorts the speed for a frame or two. Returns the highest or the
 * lowest of the last three values, to ignore short drops or short peaks.
 */
static int32_t lasting_speed(const struct vtp_gesture *g, bool highest) {
    int32_t result = g->speed;
    for (int i = 0; i < 2; i++) {
        int32_t other = g->previous_speeds[i];
        if (highest ? other > result : other < result) {
            result = other;
        }
    }
    return result;
}

/* Start on the side opposite to the motion, to have the longest way to go. */
static void touch_down(struct vtp_gesture *g, const struct vtp_gesture_config *cfg, uint32_t now) {
    int32_t left = min_x(g, cfg), right = max_x(g, cfg);
    int32_t top = EDGE_MARGIN, bottom = max_y(cfg);

    g->x = cfg->width / 2;
    g->y = cfg->height / 2;
    if (g->mode == VTP_MODE_ZOOM) {
        int32_t max = max_spread(cfg);
        if (g->pending_y < 0) {
            g->spread = max - ZOOM_REVERSE_ROOM;
        } else {
            /* A small pad needs room to at least double the distance. */
            g->spread = clamp(ZOOM_IN_START, 0, max - VTP_ZOOM_DOUBLE);
        }
    } else if (abs(g->pending_y) >= abs(g->pending_x)) {
        if (g->pending_y != 0) {
            g->y = g->pending_y > 0 ? top + REVERSE_ROOM : bottom - REVERSE_ROOM;
        }
    } else {
        g->x = g->pending_x > 0 ? left + REVERSE_ROOM : right - REVERSE_ROOM;
    }
    g->travel = 0;
    g->touched_at = now;
    g->may_tap = false;
    g->may_coast = false;
    g->top_speed = lasting_speed(g, false);
    g->state = VTP_TOUCHING;
}

/* The least motion that makes the fingers touch down. */
static int32_t start_threshold(const struct vtp_gesture *g, const struct vtp_gesture_config *cfg) {
    if (g->mode == VTP_MODE_ZOOM) {
        return ZOOM_START;
    }
    return modes[g->mode].swipe && cfg->start_threshold < SWIPE_START ? SWIPE_START
                                                                      : cfg->start_threshold;
}

static void lift(struct vtp_gesture *g, uint32_t now, enum vtp_gesture_state next) {
    g->lifted_at = now;
    g->may_coast = g->travel > 0 && !modes[g->mode].swipe;
    g->state = next;
}

static int32_t coast_limit(const struct vtp_gesture_config *cfg) {
    return cfg->coast_speed * 100 * VTP_FRAME_MS * VTP_SPEED_FRAMES / 1000;
}

/* Averaging over several frames hides the bursts from the wireless link. */
static void measure(struct vtp_gesture *g, int32_t dx, int32_t dy) {
    int32_t x = abs(dx), y = abs(dy);
    int32_t step = x > y ? x + y / 2 : y + x / 2;

    g->previous_speeds[1] = g->previous_speeds[0];
    g->previous_speeds[0] = g->speed;
    g->speed += step - g->steps[g->step_index];
    g->steps[g->step_index] = step;
    g->sum_x += dx - g->steps_x[g->step_index];
    g->sum_y += dy - g->steps_y[g->step_index];
    g->steps_x[g->step_index] = dx;
    g->steps_y[g->step_index] = dy;
    g->step_index = (g->step_index + 1) % VTP_SPEED_FRAMES;
}

static bool below_top_speed(const struct vtp_gesture *g, const struct vtp_gesture_config *cfg,
                            int32_t percent) {
    return cfg->coast_speed > 0 && g->top_speed >= coast_limit(cfg) &&
           (int64_t)lasting_speed(g, true) * 100 < (int64_t)g->top_speed * percent;
}

static bool slowing_down(struct vtp_gesture *g, const struct vtp_gesture_config *cfg) {
    int32_t speed = lasting_speed(g, false);
    if (speed > g->top_speed) {
        g->top_speed = speed;
    }
    /* A touch that hardly moved would be a tap, and gives the host no speed. */
    return g->travel >= TAP_TRAVEL && below_top_speed(g, cfg, cfg->coast_drop_percent);
}

/*
 * The ball is moved by hand again. Small motion does not count, because the ball
 * wobbles after it has stopped.
 */
static bool driven(struct vtp_gesture *g, const struct vtp_gesture_config *cfg, uint32_t now) {
    if (g->speed < g->low_speed) {
        g->low_speed = g->speed;
    }
    if (lasting_speed(g, false) > g->low_speed + g->low_speed / 3 + cfg->coast_stop) {
        return true;
    }
    if (now - g->checked_at >= DRIVEN_MS) {
        bool steady = g->speed > coast_limit(cfg) / 2 &&
                      (int64_t)g->speed * 100 >= (int64_t)g->checked_speed * 95;
        g->checked_at = now;
        g->checked_speed = g->speed;
        return steady;
    }
    return now - g->lifted_at >= SLOW_DRIVEN_MS && lasting_speed(g, false) > cfg->coast_stop;
}

/* Continue in the direction of the ball at its top speed. */
static bool carry(struct vtp_gesture *g, const struct vtp_gesture_config *cfg) {
    int32_t x = g->x + g->carry_x, y = g->y + g->carry_y;
    if (g->carry_frames == 0 || x < min_x(g, cfg) || x > max_x(g, cfg) ||
        y < EDGE_MARGIN || y > max_y(cfg)) {
        return false;
    }
    g->carry_frames--;
    g->x = x;
    g->y = y;
    return true;
}

static void start_carry(struct vtp_gesture *g, const struct vtp_gesture_config *cfg) {
    int64_t speed = g->speed > 0 ? g->speed : 1;
    int64_t top = (int64_t)g->top_speed * cfg->coast_boost_percent / 100;
    g->carry_x = g->sum_x * top / speed / VTP_SPEED_FRAMES;
    g->carry_y = g->sum_y * top / speed / VTP_SPEED_FRAMES;
    g->carry_frames = CARRY_FRAMES;
    g->pending_x = g->pending_y = 0;
    g->state = VTP_CARRYING;
}

static void coast(struct vtp_gesture *g, uint32_t now, bool released) {
    lift(g, now, VTP_COASTING);
    g->released = released;
    g->pending_x = g->pending_y = 0;
    g->low_speed = g->checked_speed = g->speed;
    g->checked_at = now;
}

/* Spread bursts from the wireless link over a few frames. */
static int32_t take_half(int32_t *pending) {
    int32_t part = (*pending + (*pending > 0) - (*pending < 0)) / 2;
    *pending -= part;
    return part;
}

/* Returns false if the contacts have to be lifted at the edge. */
static bool move(struct vtp_gesture *g, const struct vtp_gesture_config *cfg) {
    int32_t rest_x = g->pending_x, rest_y = g->pending_y;
    int32_t dx = take_half(&rest_x), dy = take_half(&rest_y);
    int32_t x = clamp(g->x + dx, min_x(g, cfg), max_x(g, cfg));
    int32_t y = clamp(g->y + dy, EDGE_MARGIN, max_y(cfg));

    /* A single step longer than the whole pad is cut at the edge. */
    if ((x != g->x + dx || y != g->y + dy) && g->travel > 0) {
        return false;
    }
    g->travel += abs(x - g->x) + abs(y - g->y);
    g->x = x;
    g->y = y;
    g->pending_x = rest_x;
    g->pending_y = rest_y;
    return true;
}

/* Returns false if the fingers cannot follow the ball any further. */
static bool move_spread(struct vtp_gesture *g, const struct vtp_gesture_config *cfg) {
    int32_t rest = g->pending_y;
    int32_t wanted = g->spread + take_half(&rest);
    int32_t spread = clamp(wanted, 0, max_spread(cfg));

    /* What does not fit is left for the next touch. */
    g->pending_y -= spread - g->spread;
    g->travel += abs(spread_length(spread) - spread_length(g->spread)) / 2;
    g->spread = spread;
    return spread == wanted;
}

/*
 * One frame of zooming with the contacts down. Unlike scrolling, it has no
 * inertia: the contacts come to rest before every lift.
 */
static void step_zoom(struct vtp_gesture *g, const struct vtp_gesture_config *cfg, uint32_t now,
                      bool same_key, struct vtp_frame *frame) {
    int32_t before = g->spread;
    bool tip = true;

    if (!same_key) {
        g->pending_y = 0;
    }
    if (same_key && move_spread(g, cfg)) {
        g->state = VTP_TOUCHING;
    } else if (g->state != VTP_RESTING || g->spread != before) {
        g->state = VTP_RESTING;
        g->rest_frames = g->spread == before;
    } else if (g->rest_frames < ZOOM_REST_FRAMES) {
        g->rest_frames++;
    } else if (g->travel >= TAP_TRAVEL || now - g->touched_at >= cfg->min_contact_ms) {
        tip = false;
        g->state = same_key ? VTP_ARMED : VTP_IDLE;
    }
    make_frame(g, cfg, tip, frame);
}

void vtp_settle_press(struct vtp_settle *s) { memset(s, 0, sizeof(*s)); }

void vtp_settle_release(struct vtp_settle *s, uint32_t now) {
    s->settling = s->moved;
    s->released_at = now;
}

void vtp_settle_motion(struct vtp_settle *s, uint32_t now) {
    s->moved = true;
    s->moved_at = now;
}

bool vtp_settle_drop(struct vtp_settle *s, uint32_t now, uint32_t rest_ms, uint32_t max_ms) {
    if (s->settling && (now - s->moved_at >= rest_ms || now - s->released_at >= max_ms)) {
        s->settling = false;
    }
    s->moved_at = now;
    return s->settling;
}

void vtp_gesture_reset(struct vtp_gesture *g) { memset(g, 0, sizeof(*g)); }

bool vtp_gesture_step(struct vtp_gesture *g, const struct vtp_gesture_config *cfg, uint32_t now,
                      enum vtp_mode mode, int32_t dx, int32_t dy, struct vtp_frame *frame) {
    bool same_key = mode == g->mode;

    if (mode == VTP_MODE_ZOOM) {
        dx = 0;
    }
    if (mode == VTP_MODE_ZOOM || g->mode == VTP_MODE_ZOOM) {
        measure(g, 0, 0); /* the speed is only used to scroll */
    } else {
        measure(g, dx, dy);
    }

    switch (g->state) {
    case VTP_IDLE:
        if (mode == VTP_MODE_NONE) {
            return false;
        }
        g->mode = mode;
        g->pending_x = dx;
        g->pending_y = dy;
        g->state = VTP_ARMED;
        g->armed_at = now;
        g->may_tap = modes[mode].swipe;
        if (!modes[mode].swipe && g->may_coast && now - g->lifted_at < cfg->inertia_ms) {
            touch_down(g, cfg, now);
            make_frame(g, cfg, true, frame);
            return true;
        }
        g->may_coast = false;
        break;

    case VTP_ARMED:
        if (!same_key) {
            if (mode == VTP_MODE_NONE && g->may_tap && now - g->armed_at <= TAP_PRESS_MS) {
                g->pending_x = g->pending_y = 0;
                touch_down(g, cfg, now);
                g->state = VTP_TAPPING;
                make_frame(g, cfg, true, frame);
                return true;
            }
            g->state = VTP_IDLE;
            return false;
        }
        g->pending_x += dx;
        g->pending_y += dy;
        break;

    case VTP_TOUCHING:
        g->pending_x += dx;
        g->pending_y += dy;
        if (g->mode == VTP_MODE_ZOOM) {
            step_zoom(g, cfg, now, same_key, frame);
            return true;
        }
        if (!same_key) {
            if (g->travel < TAP_TRAVEL && now - g->touched_at < cfg->min_contact_ms) {
                g->state = VTP_HOLDING;
                make_frame(g, cfg, true, frame);
                return true;
            }
            make_frame(g, cfg, false, frame);
            if (g->travel > 0 && g->speed > 0) {
                coast(g, now, true);
            } else {
                /* The contacts rested before the lift, so there is no inertia. */
                lift(g, now, VTP_IDLE);
                g->may_coast = false;
            }
            return true;
        }
        if (slowing_down(g, cfg)) {
            start_carry(g, cfg);
            carry(g, cfg);
            make_frame(g, cfg, true, frame);
            return true;
        }
        if (!move(g, cfg)) {
            make_frame(g, cfg, false, frame);
            /*
             * Do not come back from the edge just to coast a moment later. One push
             * is one swipe, so there only motion that goes on starts another.
             */
            if (modes[g->mode].swipe ||
                (g->travel >= TAP_TRAVEL && below_top_speed(g, cfg, 90))) {
                coast(g, now, false);
            } else {
                lift(g, now, VTP_LIFTED);
            }
            return true;
        }
        make_frame(g, cfg, true, frame);
        return true;

    case VTP_LIFTED:
        if (!same_key) {
            g->state = VTP_IDLE;
            return false;
        }
        g->pending_x += dx;
        g->pending_y += dy;
        touch_down(g, cfg, now);
        make_frame(g, cfg, true, frame);
        return true;

    case VTP_CARRYING:
        if (same_key && carry(g, cfg)) {
            make_frame(g, cfg, true, frame);
            return true;
        }
        make_frame(g, cfg, false, frame);
        coast(g, now, !same_key);
        return true;

    case VTP_COASTING:
        if (mode != VTP_MODE_NONE && !same_key) {
            g->state = VTP_IDLE;
            return false;
        }
        if (modes[g->mode].swipe && (mode == VTP_MODE_NONE || g->released)) {
            /* The next press starts afresh, as there is no inertia to stop. */
            g->may_coast = false;
            g->state = VTP_IDLE;
            return false;
        }
        g->released |= mode == VTP_MODE_NONE;
        if (!modes[g->mode].swipe && cfg->coast_ms > 0 && g->may_coast &&
            now - g->lifted_at >= cfg->coast_ms) {
            g->pending_x = g->pending_y = 0;
            touch_down(g, cfg, now);
            if (mode == VTP_MODE_NONE) {
                g->state = VTP_HOLDING;
            }
            make_frame(g, cfg, true, frame);
            return true;
        }
        /* Pressing the key again stops the inertia, like moving the ball. */
        if (mode != VTP_MODE_NONE && (g->released || driven(g, cfg, now))) {
            g->pending_x = dx;
            g->pending_y = dy;
            touch_down(g, cfg, now);
            make_frame(g, cfg, true, frame);
            return true;
        }
        if (now - g->lifted_at >= cfg->inertia_ms) {
            g->pending_x = g->pending_y = 0;
            g->may_coast = false;
            g->state = mode != VTP_MODE_NONE ? VTP_ARMED : VTP_IDLE;
        }
        return false;

    case VTP_HOLDING:
        if (same_key) {
            g->pending_x = dx;
            g->pending_y = dy;
            g->state = VTP_TOUCHING;
        } else if (now - g->touched_at >= cfg->min_contact_ms) {
            make_frame(g, cfg, false, frame);
            lift(g, now, VTP_IDLE);
            /* The contacts rested before the lift, so there is no inertia. */
            g->may_coast = false;
            return true;
        }
        make_frame(g, cfg, true, frame);
        return true;

    case VTP_RESTING:
        g->pending_y += dy;
        step_zoom(g, cfg, now, same_key, frame);
        return true;

    case VTP_TAPPING:
        if (now - g->touched_at >= TAP_CONTACT_MS) {
            make_frame(g, cfg, false, frame);
            g->state = VTP_IDLE;
            return true;
        }
        make_frame(g, cfg, true, frame);
        return true;
    }

    /* Armed: touch down only once the ball moves. */
    if (abs(g->pending_x) + abs(g->pending_y) < start_threshold(g, cfg)) {
        return false;
    }
    touch_down(g, cfg, now);
    make_frame(g, cfg, true, frame);
    return true;
}
