/*
 * Copyright (c) 2026 ihiroky
 *
 * SPDX-License-Identifier: MIT
 *
 * Runs on the build host. With "descriptor", prints the report descriptor.
 */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../src/descriptor.h"
#include "../src/gesture.h"
#include "../src/params.h"

#define FRAME_MS 8
#define NONE VTP_MODE_NONE
#define SCROLL VTP_MODE_SCROLL
#define ZOOM VTP_MODE_ZOOM
#define SWIPE3 VTP_MODE_3F
#define SWIPE4 VTP_MODE_4F

static struct vtp_gesture_config cfg = {
    .width = 20000, .height = 16000, .start_threshold = 8, .min_contact_ms = 350, .inertia_ms = 3000,
    .coast_ms = 900, .coast_speed = 70, .coast_drop_percent = 80,
    .coast_boost_percent = 100, .coast_stop = 100,
};

static struct vtp_gesture g;
static struct vtp_frame f;
static uint32_t now;
static bool touching;
static int touches, lifts, last_y, moved_y;
static uint32_t down_at, contact_ms;
static int still_frames;    /* reports without motion so far */
static double zoomed, last_spread; /* sum of log2 of the zoom factors */

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            printf("%s:%d: failed: %s\n", __func__, __LINE__, #cond);                              \
            exit(1);                                                                               \
        }                                                                                          \
    } while (0)

static void begin(void) {
    vtp_gesture_reset(&g);
    now = 1000;
    touching = false;
    touches = lifts = moved_y = 0;
    zoomed = 0;
}

/* Steps once and checks the rules every report has to follow. */
static bool step(enum vtp_mode mode, int dx, int dy) {
    struct vtp_frame before = f;
    now += FRAME_MS;
    bool sent = vtp_gesture_step(&g, &cfg, now, mode, dx, dy, &f);
    if (!sent) {
        CHECK(!touching); /* contacts are reported in every frame while down */
        return false;
    }
    CHECK(f.count == (g.mode == SWIPE4 ? 4 : g.mode == SWIPE3 ? 3 : 2));
    CHECK(!touching || f.count == before.count);
    for (int i = 0; i < f.count; i++) {
        CHECK(f.x[i] <= cfg.width && f.y[i] <= cfg.height);
        CHECK(i == 0 || f.x[i] > f.x[i - 1]);
    }
    if (f.tip && !touching) {
        touches++;
        down_at = now;
        still_frames = 0;
    } else {
        CHECK(touching);
        if (f.tip) {
            moved_y += f.y[0] - last_y;
            zoomed += log2((f.x[1] - f.x[0]) / last_spread);
            still_frames = memcmp(f.x, before.x, sizeof(f.x)) == 0 ? still_frames + 1 : 0;
        } else {
            lifts++;
            contact_ms = now - down_at;
            CHECK(memcmp(f.x, before.x, sizeof(f.x)) == 0);
            CHECK(memcmp(f.y, before.y, sizeof(f.y)) == 0);
        }
    }
    touching = f.tip;
    last_y = f.y[0];
    last_spread = f.x[1] - f.x[0];
    return true;
}

static void run(int frames, enum vtp_mode mode, int dx, int dy) {
    while (frames-- > 0) {
        step(mode, dx, dy);
    }
}

static void test_key_without_motion(void) {
    begin();
    run(100, SCROLL, 0, 0);
    run(10, NONE, 0, 0);
    CHECK(touches == 0);
}

static void test_scroll_and_release(void) {
    begin();
    run(20, SCROLL, 0, 100);
    CHECK(touches == 1 && lifts == 0 && moved_y > 1500);
    step(NONE, 0, 0);
    CHECK(lifts == 1); /* lifted at once, to keep the speed for inertia */
    run(10, NONE, 0, 0);
    CHECK(touches == 1);
}

static void test_rest_keeps_reporting(void) {
    begin();
    run(10, SCROLL, 0, 50); /* too slow for inertia */
    run(200, SCROLL, 0, 0);
    CHECK(touching && lifts == 0 && moved_y == 500);
}

static void test_small_motion_is_no_tap(void) {
    begin();
    step(SCROLL, 0, 20);
    run(100, NONE, 0, 0);
    CHECK(touches == 1 && lifts == 1 && contact_ms >= 350);
}

static void test_edge(int dy) {
    begin();
    run(1500, SCROLL, 0, dy);
    CHECK(touches > 3 && lifts == touches - 1);
    /* No motion is lost by returning from the edge, only delayed. */
    run(30, SCROLL, 0, 0);
    CHECK(moved_y == 1500 * dy);
}

static void test_press_stops_inertia(void) {
    begin();
    run(20, SCROLL, 0, 100);
    step(NONE, 0, 0);
    run(20, NONE, 0, 0);
    CHECK(step(SCROLL, 0, 0) && touches == 2);
    run(100, NONE, 0, 0);
    CHECK(lifts == 2 && contact_ms >= 350);
    CHECK(!step(SCROLL, 0, 0));
}

static void test_inertia_expires(void) {
    begin();
    run(20, SCROLL, 0, 100);
    step(NONE, 0, 0);
    run(400, NONE, 0, 0);
    CHECK(!step(SCROLL, 0, 0));
}

static void test_press_again_while_holding(void) {
    begin();
    step(SCROLL, 0, 20);
    run(5, NONE, 0, 0);
    run(10, SCROLL, 0, 100);
    CHECK(touches == 1 && lifts == 0 && moved_y > 0);
}

/* A push as recorded from a Rokibo: the ball stops about 0.2 s after its top speed. */
static void push(enum vtp_mode mode, int top) {
    static const int percent[] = {10, 35, 60, 80, 90, 100, 100, 100, 100, 95, 85, 80, 75,
                                  70, 62, 55, 48, 42, 36, 30, 25, 20, 16, 12, 9,  6,  3};
    for (unsigned i = 0; i < sizeof(percent) / sizeof(percent[0]); i++) {
        step(mode, 0, top * percent[i] / 100);
    }
}

static void test_coast_after_push(void) {
    begin();
    push(SCROLL, 200);
    run(20, SCROLL, 0, 0);
    CHECK(touches == 1 && lifts == 1 && g.state == VTP_COASTING);
    /* A resting ball wobbles by a count or two, which must not stop the inertia. */
    for (int i = 0; i < 60; i++) {
        step(SCROLL, 0, i % 6 == 0 ? 4 : i % 6 == 3 ? -4 : 0);
    }
    CHECK(touches == 1);
    /* Moving the ball on purpose does. */
    run(12, SCROLL, 0, 20);
    CHECK(touches == 2 && touching);
}

static void test_speed_at_lift(void) {
    begin();
    int32_t y[2000];
    int n = 0;
    y[n++] = 0;
    for (int i = 0; i < 60 && lifts == 0; i++) {
        step(SCROLL, 0, i < 6 ? 30 * i : i < 12 ? 180 : i < 30 ? 180 - 10 * (i - 12) : 0);
        if (touching) {
            y[n++] = last_y;
        }
    }
    CHECK(lifts == 1 && n > 7);
    int per_frame = (y[n - 1] - y[n - 6]) / 5;
    CHECK(per_frame > 180 * 85 / 100 && per_frame <= 185);
}

static void test_coasting_ends(void) {
    begin();
    push(SCROLL, 200);
    while (touching) {
        step(SCROLL, 0, 0);
    }
    uint32_t start = now;
    while (!touching && now - start < 5000) {
        step(SCROLL, 0, 0);
    }
    CHECK(touches == 2 && now - start >= 900 && now - start < 920);
    run(100, SCROLL, 0, 0);
    CHECK(touching && lifts == 1);
    run(100, NONE, 0, 0);
    CHECK(lifts == 2 && g.state == VTP_IDLE);
}

static void test_coasting_without_limit(void) {
    cfg.coast_ms = 0;
    for (int held = 0; held <= 1; held++) {
        begin();
        push(SCROLL, 200);
        run(700, held ? SCROLL : NONE, 0, 0);
        CHECK(touches == 1 && lifts == 1 && g.state == (held ? VTP_ARMED : VTP_IDLE));
    }
    cfg.coast_ms = 900;
}

static void test_push_again_while_coasting(void) {
    begin();
    push(SCROLL, 200);
    run(5, SCROLL, 0, 0); /* still carrying when the ball stops */
    CHECK(!touching);
    push(SCROLL, -200);
    CHECK(touches == 2);
    run(20, SCROLL, 0, 0);
    CHECK(lifts == 2);
}

static void test_release_while_carrying(void) {
    begin();
    for (int i = 0; i < 60 && g.state != VTP_CARRYING; i++) {
        step(SCROLL, 0, i < 10 ? 200 : 100);
    }
    CHECK(g.state == VTP_CARRYING);
    step(NONE, 0, 0);
    CHECK(lifts == 1 && g.state == VTP_COASTING);
    /* The inertia ends in time without the key, too, and not by a tap. */
    run(110, NONE, 0, 0);
    CHECK(!touching);
    run(100, NONE, 0, 0);
    CHECK(touches == 2 && lifts == 2 && contact_ms >= 350 && g.state == VTP_IDLE);
}

static void test_steady_after_slowing(void) {
    begin();
    run(12, SCROLL, 0, 200);
    run(60, SCROLL, 0, 120);
    CHECK(touches >= 2 && g.state != VTP_COASTING);
}

/* Motion delayed by the wireless link arrives in a later frame, all at once. */
static void test_bursts_are_not_slowing(void) {
    srand(2);
    for (int round = 0; round < 2000; round++) {
        begin();
        int late = 0;
        for (int i = 0; i < 100; i++) {
            late += 90 + rand() % 21;
            bool deliver = i % 3 == 2 || rand() % 3 != 0;
            step(SCROLL, 0, deliver ? late : 0);
            late = deliver ? 0 : late;
            CHECK(g.state != VTP_COASTING && g.state != VTP_CARRYING);
        }
    }
}

static void test_slow_scroll_does_not_coast(void) {
    begin();
    run(20, SCROLL, 0, 50);
    for (int i = 50; i > 0; i--) {
        step(SCROLL, 0, 50 * i / 50);
    }
    run(100, SCROLL, 0, 0);
    CHECK(touching && lifts == 0);
}

static void test_settle(void) {
    struct vtp_settle s;

    /* The ball keeps rolling after the release: dropped until it rests. */
    vtp_settle_press(&s);
    CHECK(!vtp_settle_drop(&s, 90, 80, 1000));
    vtp_settle_motion(&s, 100);
    vtp_settle_release(&s, 105);
    CHECK(vtp_settle_drop(&s, 110, 80, 1000));
    CHECK(vtp_settle_drop(&s, 180, 80, 1000));
    CHECK(!vtp_settle_drop(&s, 260, 80, 1000));
    CHECK(!vtp_settle_drop(&s, 268, 80, 1000));

    /* Motion that never rests is dropped for a limited time. */
    vtp_settle_press(&s);
    vtp_settle_motion(&s, 1000);
    vtp_settle_release(&s, 1000);
    for (uint32_t t = 1008; t < 2000; t += 8) {
        CHECK(vtp_settle_drop(&s, t, 80, 1000));
    }
    CHECK(!vtp_settle_drop(&s, 2000, 80, 1000));

    /* The ball rested before the release, or never moved: the cursor is free. */
    vtp_settle_press(&s);
    vtp_settle_motion(&s, 3000);
    vtp_settle_release(&s, 3200);
    CHECK(!vtp_settle_drop(&s, 3208, 80, 1000));
    vtp_settle_press(&s);
    vtp_settle_release(&s, 4000);
    CHECK(!vtp_settle_drop(&s, 4001, 80, 1000));
}

static bool near(double a, double b, double tolerance) { return fabs(a - b) <= tolerance; }

static void test_zoom_factor(void) {
    /* The same motion zooms by the same factor, wherever the fingers are. */
    begin();
    for (int i = 0; i < 3; i++) {
        double before = zoomed;
        run(20, ZOOM, 0, VTP_ZOOM_DOUBLE / 2 / 20);
        run(20, ZOOM, 0, 0);
        CHECK(near(zoomed - before, 0.5, 0.002));
        CHECK(near((f.x[0] + f.x[1]) / 2.0, cfg.width / 2, 1) && f.y[0] == cfg.height / 2);
        CHECK(f.y[1] == f.y[0] && touches == 1);
    }
    /* The way back returns to the start. */
    run(60, ZOOM, 0, -VTP_ZOOM_DOUBLE / 40);
    run(20, ZOOM, 0, 0);
    CHECK(near(zoomed, 0, 0.002) && touches == 1 && lifts == 0);

    /* It does not matter how the motion is split over the frames. */
    for (int split = 1; split <= 256; split *= 4) {
        begin();
        run(split, ZOOM, 0, VTP_ZOOM_DOUBLE / split);
        run(30, ZOOM, 0, 0);
        CHECK(near(zoomed, 1, 0.002));
    }
}

static void test_zoom_over_the_edge(int dy) {
    begin();
    run(1000, ZOOM, 0, dy);
    CHECK(touches > 3);
    run(100, ZOOM, 0, 0);
    CHECK(near(zoomed, 1000.0 * dy / VTP_ZOOM_DOUBLE, 0.01));
    CHECK(touching && lifts == touches - 1);
}

static void test_zoom_rests_before_lift(void) {
    begin();
    run(30, ZOOM, 0, 2000);
    for (int i = 0; i < 10 && touching; i++) {
        step(NONE, 0, 0);
    }
    CHECK(lifts == 1 && still_frames >= 3 && g.state == VTP_IDLE);
    /* There is no inertia to stop. */
    run(50, ZOOM, 0, 0);
    CHECK(touches == 1);
}

static void test_zoom_ignores_the_rest(void) {
    begin();
    run(100, ZOOM, 500, 0);
    for (int i = 0; i < 100; i++) { /* the ball wobbles by a count or two */
        step(ZOOM, 0, i % 6 == 0 ? 109 : i % 6 == 3 ? -109 : 0);
    }
    CHECK(touches == 0);
    /* A touch that hardly moves is no tap. */
    step(ZOOM, 0, 500);
    run(100, NONE, 0, 0);
    CHECK(touches == 1 && lifts == 1 && contact_ms >= 350);
    /* A push that stops does not coast. */
    begin();
    run(20, ZOOM, 0, 3000);
    run(500, ZOOM, 0, 0);
    CHECK(touches == 1 && touching);
}

static void test_zoom_reverses_at_the_edge(void) {
    begin();
    step(ZOOM, 0, 500);
    /* Closes completely, then opens again before the lift. */
    while (g.state != VTP_RESTING) {
        step(ZOOM, 0, -4000);
    }
    run(20, ZOOM, 0, 4000);
    CHECK(touches == 1 && lifts == 0 && g.state == VTP_TOUCHING);
}

static void test_switch_between_modes(void) {
    begin();
    run(20, SCROLL, 0, 100);
    step(NONE, 0, 0);
    CHECK(lifts == 1);
    /* The zoom key stops the inertia, too, and zooms both ways from there. */
    run(3, ZOOM, 0, 0);
    CHECK(touches == 2 && touching);
    run(20, ZOOM, 0, 2000);
    run(20, ZOOM, 0, -2000);
    CHECK(touches == 2);
    /* Directly to the other key: the zoom ends first. */
    run(20, SCROLL, 0, 100);
    CHECK(touches == 3 && lifts == 2 && touching);
    CHECK(f.x[1] - f.x[0] == 1800);
}

static void test_zoom_on_a_small_pad(void) {
    struct vtp_gesture_config saved = cfg;
    cfg.width = 6400;
    cfg.height = 3200;
    test_zoom_over_the_edge(2000);
    test_zoom_over_the_edge(-2000);
    cfg = saved;
}

static void test_swipe(enum vtp_mode mode) {
    /* A push is one swipe, completed without releasing the key. */
    for (int dy = -200; dy <= 200; dy += 400) {
        begin();
        push(mode, dy);
        run(400, mode, 0, 0);
        CHECK(touches == 1 && lifts == 1 && (dy > 0 ? moved_y > 3000 : moved_y < -3000));
        /* So is the next one. */
        push(mode, -dy);
        run(20, mode, 0, 0);
        CHECK(touches == 2 && lifts == 2);
        run(10, NONE, 0, 0);
        CHECK(touches == 2 && g.state == VTP_IDLE);
    }
    /* Even if it reaches the edge. */
    for (int top = 300; top <= 900; top += 50) {
        begin();
        push(mode, top);
        run(400, mode, 0, 0);
        CHECK(touches == 1 && lifts == 1);
    }
    /* A slow swipe ends with the key. */
    begin();
    run(50, mode, 50, 0);
    CHECK(touches == 1 && lifts == 0);
    step(NONE, 0, 0);
    CHECK(lifts == 1);
    /* At the edge the fingers return, like for scrolling. */
    begin();
    run(1000, mode, 0, 100);
    CHECK(touches > 3 && lifts == touches - 1);
}

static void check_tap(enum vtp_mode mode) {
    int before = touches;
    run(10, mode, 0, 0);
    run(20, NONE, 0, 0);
    CHECK(touches == before + 1 && lifts == touches && g.state == VTP_IDLE);
    CHECK(contact_ms >= 50 && contact_ms < 60 && still_frames >= 5);
}

static void test_tap(enum vtp_mode mode) {
    begin();
    check_tap(mode);
    check_tap(mode);
    /* The shortest press is seen for one frame. */
    step(mode, 0, 0);
    run(20, NONE, 0, 0);
    CHECK(touches == 3 && lifts == 3 && contact_ms < 60);
    /* A wobble does not prevent it. */
    begin();
    for (int i = 0; i < 20; i++) {
        step(mode, 0, i % 6 == 0 ? 8 : i % 6 == 3 ? -8 : 0);
    }
    run(20, NONE, 0, 0);
    CHECK(touches == 1 && lifts == 1 && contact_ms < 60);
    /* Holding the key for longer does nothing. */
    begin();
    run(30, mode, 0, 0);
    run(100, NONE, 0, 0);
    CHECK(touches == 0);
    /* Neither does changing to another key. */
    run(5, mode, 0, 0);
    run(5, SCROLL, 0, 0);
    run(20, NONE, 0, 0);
    CHECK(touches == 0);
    /* A short swipe is no tap. */
    begin();
    step(mode, 0, 200);
    run(100, NONE, 0, 0);
    CHECK(touches == 1 && lifts == 1 && contact_ms >= 350);
}

static void test_tap_after_motion(enum vtp_mode mode) {
    /* Right after a scroll or a swipe, the key does not touch down by itself. */
    const enum vtp_mode earlier[] = {SCROLL, mode};
    for (int i = 0; i < 2; i++) {
        begin();
        run(20, earlier[i], 0, 100);
        step(NONE, 0, 0);
        CHECK(lifts == 1);
        run(3, NONE, 0, 0);
        check_tap(mode);
    }
    /* A swipe leaves no inertia for the scroll key to stop. */
    begin();
    push(mode, 200);
    run(20, mode, 0, 0);
    CHECK(lifts == 1 && g.state == VTP_COASTING);
    run(20, SCROLL, 0, 0);
    CHECK(touches == 1);
    /* Even when pressed in the very next frame. */
    begin();
    run(20, mode, 0, 100);
    step(NONE, 0, 0);
    run(100, mode, 0, 0);
    CHECK(touches == 1);
}

static void test_swipe_on_a_small_pad(void) {
    struct vtp_gesture_config saved = cfg;
    cfg.width = 6400;
    cfg.height = 3200;
    for (enum vtp_mode mode = SWIPE3; mode <= SWIPE4; mode++) {
        for (int dx = -50; dx <= 50; dx += 100) {
            begin();
            run(20, mode, dx, 0);
            CHECK(touches == 1 && g.travel >= 900);
            run(1000, mode, dx, dx);
        }
        test_tap(mode);
    }
    cfg = saved;
}

static void test_random(void) {
    begin();
    srand(1);
    for (int i = 0; i < 1000000; i++) {
        static const enum vtp_mode modes[] = {NONE,   SCROLL, SCROLL, ZOOM,   NONE, ZOOM,
                                              SCROLL, SWIPE3, NONE,   SWIPE4, ZOOM, SWIPE3,
                                              SWIPE4, SCROLL, SWIPE4};
        enum vtp_mode mode = modes[(i / 50 + rand() % 2) % 15];
        int range = mode == ZOOM ? 100000 : 10000;
        bool rest = i / 400 % 2;
        step(mode, rest ? 0 : rand() % 4001 - 2000, rest ? 0 : rand() % (2 * range + 1) - range);
    }
    run(200, NONE, 0, 0);
    CHECK(!touching && touches == lifts && g.state == VTP_IDLE);
}

static void test_scale_by_mode(void) {
    const struct vtp_params params = {.scroll_scale_percent = 300, .swipe_scale_percent = 700};
    CHECK(vtp_scale_percent(&params, SCROLL) == 300);
    CHECK(vtp_scale_percent(&params, SWIPE3) == 700);
    CHECK(vtp_scale_percent(&params, SWIPE4) == 700);
}

int main(int argc, char **argv) {
    if (argc > 1 && strcmp(argv[1], "descriptor") == 0) {
        static const uint8_t descriptor[] = PTP_REPORT_DESCRIPTOR(20000, 16000);
        for (size_t i = 0; i < sizeof(descriptor); i++) {
            printf("%02x ", descriptor[i]);
        }
        printf("\n");
        return 0;
    }

    CHECK(sizeof(struct ptp_report) == 30);
    test_key_without_motion();
    test_scroll_and_release();
    test_rest_keeps_reporting();
    test_small_motion_is_no_tap();
    test_edge(50);
    test_edge(-50);
    test_coast_after_push();
    test_speed_at_lift();
    test_coasting_ends();
    test_coasting_without_limit();
    test_push_again_while_coasting();
    test_release_while_carrying();
    test_steady_after_slowing();
    test_bursts_are_not_slowing();
    test_slow_scroll_does_not_coast();
    test_press_stops_inertia();
    test_inertia_expires();
    test_press_again_while_holding();
    test_settle();
    test_zoom_factor();
    test_zoom_over_the_edge(2000);
    test_zoom_over_the_edge(-2000);
    test_zoom_rests_before_lift();
    test_zoom_ignores_the_rest();
    test_zoom_reverses_at_the_edge();
    test_switch_between_modes();
    test_zoom_on_a_small_pad();
    for (enum vtp_mode mode = SWIPE3; mode <= SWIPE4; mode++) {
        test_swipe(mode);
        test_tap(mode);
        test_tap_after_motion(mode);
    }
    test_swipe_on_a_small_pad();
    test_scale_by_mode();
    test_random();
    printf("ok\n");
    return 0;
}
