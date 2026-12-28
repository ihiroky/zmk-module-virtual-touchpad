/*
 * Copyright (c) 2026 ihiroky
 *
 * SPDX-License-Identifier: MIT
 *
 * USB HID interface of the virtual Windows Precision Touchpad.
 */

#define DT_DRV_COMPAT ihiroky_input_processor_virtual_touchpad

#include <errno.h>

#include <zephyr/device.h>
#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/usb/class/usb_hid.h>
#include <zephyr/usb/usb_device.h>

#include <zmk/endpoints.h>
#include <zmk/event_manager.h>
#include <zmk/events/usb_conn_state_changed.h>
#include <zmk/usb.h>

#include "descriptor.h"
#include "usb_ptp.h"

LOG_MODULE_DECLARE(virtual_touchpad, CONFIG_ZMK_VIRTUAL_TOUCHPAD_LOG_LEVEL);

#define HID_DEVICE_NAME CONFIG_USB_HID_DEVICE_NAME "_" STRINGIFY(DT_INST_PROP(0, hid_index))
#define USB_PTP_INIT_PRIORITY 92

BUILD_ASSERT(USB_PTP_INIT_PRIORITY < CONFIG_ZMK_USB_INIT_PRIORITY);
BUILD_ASSERT(DT_INST_PROP(0, hid_index) > 0 &&
                 DT_INST_PROP(0, hid_index) < CONFIG_USB_HID_DEVICE_COUNT,
             "Raise CONFIG_USB_HID_DEVICE_COUNT; hid-index 0 is ZMK's keyboard");
BUILD_ASSERT(sizeof(struct ptp_report) <= CONFIG_HID_INTERRUPT_EP_MPS,
             "Set CONFIG_HID_INTERRUPT_EP_MPS=64 to fit the touchpad report");

#define REPORT_TYPE_FEATURE 0x03
#define INPUT_MODE_MOUSE 0
#define INPUT_MODE_TOUCHPAD 3
#define SWITCH_SURFACE BIT(0)
#define SWITCH_BUTTON BIT(1)
/* A completion can get lost when the host resets the bus. */
#define SEND_TIMEOUT_MS 200

static const uint8_t report_descriptor[] =
    PTP_REPORT_DESCRIPTOR(DT_INST_PROP(0, width), DT_INST_PROP(0, height));

static uint8_t caps_report[] = {PTP_REPORT_ID_CAPS, VTP_MAX_CONTACTS}; /* pad type 0: click-pad */
static uint8_t input_mode_report[] = {PTP_REPORT_ID_INPUT_MODE, INPUT_MODE_MOUSE};
static uint8_t switches_report[] = {PTP_REPORT_ID_SWITCHES, SWITCH_SURFACE | SWITCH_BUTTON};

/* Microsoft's default blob for devices without certification. */
static uint8_t hqa_report[] = {
    PTP_REPORT_ID_HQA,
    0xfc, 0x28, 0xfe, 0x84, 0x40, 0xcb, 0x9a, 0x87, 0x0d, 0xbe, 0x57, 0x3c, 0xb6, 0x70, 0x09, 0x88, 0x07,
    0x97, 0x2d, 0x2b, 0xe3, 0x38, 0x34, 0xb6, 0x6c, 0xed, 0xb0, 0xf7, 0xe5, 0x9c, 0xf6, 0xc2, 0x2e, 0x84,
    0x1b, 0xe8, 0xb4, 0x51, 0x78, 0x43, 0x1f, 0x28, 0x4b, 0x7c, 0x2d, 0x53, 0xaf, 0xfc, 0x47, 0x70, 0x1b,
    0x59, 0x6f, 0x74, 0x43, 0xc4, 0xf3, 0x47, 0x18, 0x53, 0x1a, 0xa2, 0xa1, 0x71, 0xc7, 0x95, 0x0e, 0x31,
    0x55, 0x21, 0xd3, 0xb5, 0x1e, 0xe9, 0x0c, 0xba, 0xec, 0xb8, 0x89, 0x19, 0x3e, 0xb3, 0xaf, 0x75, 0x81,
    0x9d, 0x53, 0xb9, 0x41, 0x57, 0xf4, 0x6d, 0x39, 0x25, 0x29, 0x7c, 0x87, 0xd9, 0xb4, 0x98, 0x45, 0x7d,
    0xa7, 0x26, 0x9c, 0x65, 0x3b, 0x85, 0x68, 0x89, 0xd7, 0x3b, 0xbd, 0xff, 0x14, 0x67, 0xf2, 0x2b, 0xf0,
    0x2a, 0x41, 0x54, 0xf0, 0xfd, 0x2c, 0x66, 0x7c, 0xf8, 0xc0, 0x8f, 0x33, 0x13, 0x03, 0xf1, 0xd3, 0xc1, 0x0b,
    0x89, 0xd9, 0x1b, 0x62, 0xcd, 0x51, 0xb7, 0x80, 0xb8, 0xaf, 0x3a, 0x10, 0xc1, 0x8a, 0x5b, 0xe8, 0x8a,
    0x56, 0xf0, 0x8c, 0xaa, 0xfa, 0x35, 0xe9, 0x42, 0xc4, 0xd8, 0x55, 0xc3, 0x38, 0xcc, 0x2b, 0x53, 0x5c,
    0x69, 0x52, 0xd5, 0xc8, 0x73, 0x02, 0x38, 0x7c, 0x73, 0xb6, 0x41, 0xe7, 0xff, 0x05, 0xd8, 0x2b, 0x79,
    0x9a, 0xe2, 0x34, 0x60, 0x8f, 0xa3, 0x32, 0x1f, 0x09, 0x78, 0x62, 0xbc, 0x80, 0xe3, 0x0f, 0xbd, 0x65,
    0x20, 0x08, 0x13, 0xc1, 0xe2, 0xee, 0x53, 0x2d, 0x86, 0x7e, 0xa7, 0x5a, 0xc5, 0xd3, 0x7d, 0x98, 0xbe,
    0x31, 0x48, 0x1f, 0xfb, 0xda, 0xaf, 0xa2, 0xa8, 0x6a, 0x89, 0xd6, 0xbf, 0xf2, 0xd3, 0x32, 0x2a, 0x9a,
    0xe4, 0xcf, 0x17, 0xb7, 0xb8, 0xf4, 0xe1, 0x33, 0x08, 0x24, 0x8b, 0xc4, 0x43, 0xa5, 0xe5, 0x24, 0xc2,
};
BUILD_ASSERT(sizeof(hqa_report) == 1 + 256);

static const struct device *hid;
static atomic_t input_mode = ATOMIC_INIT(INPUT_MODE_MOUSE);
static atomic_t switches = ATOMIC_INIT(SWITCH_SURFACE | SWITCH_BUTTON);

/* The USB controller reads this buffer asynchronously. */
static struct ptp_report report;
static K_SEM_DEFINE(endpoint_ready, 1, 1);
static int64_t sent_at;

static int get_report(const struct device *dev, struct usb_setup_packet *setup, int32_t *len,
                      uint8_t **data) {
    if (setup->wValue >> 8 != REPORT_TYPE_FEATURE) {
        return -ENOTSUP;
    }

    switch (setup->wValue & 0xFF) {
    case PTP_REPORT_ID_CAPS:
        *data = caps_report;
        *len = sizeof(caps_report);
        return 0;
    case PTP_REPORT_ID_HQA:
        *data = hqa_report;
        *len = sizeof(hqa_report);
        return 0;
    case PTP_REPORT_ID_INPUT_MODE:
        input_mode_report[1] = atomic_get(&input_mode);
        *data = input_mode_report;
        *len = sizeof(input_mode_report);
        return 0;
    case PTP_REPORT_ID_SWITCHES:
        switches_report[1] = atomic_get(&switches);
        *data = switches_report;
        *len = sizeof(switches_report);
        return 0;
    default:
        return -ENOTSUP;
    }
}

static int set_report(const struct device *dev, struct usb_setup_packet *setup, int32_t *len,
                      uint8_t **data) {
    if (setup->wValue >> 8 != REPORT_TYPE_FEATURE || *len < 2) {
        return -ENOTSUP;
    }

    uint8_t value = (*data)[1];
    switch (setup->wValue & 0xFF) {
    case PTP_REPORT_ID_INPUT_MODE:
        LOG_INF("Input mode %d", value);
        atomic_set(&input_mode,
                   value == INPUT_MODE_TOUCHPAD ? INPUT_MODE_TOUCHPAD : INPUT_MODE_MOUSE);
        return 0;
    case PTP_REPORT_ID_SWITCHES:
        LOG_INF("Function switches 0x%02x", value);
        atomic_set(&switches, value & (SWITCH_SURFACE | SWITCH_BUTTON));
        return 0;
    default:
        return -ENOTSUP;
    }
}

static void report_complete(const struct device *dev) { k_sem_give(&endpoint_ready); }

static const struct hid_ops ops = {
    .get_report = get_report,
    .set_report = set_report,
    .int_in_ready = report_complete,
};

bool vtp_usb_ready(void) {
    return hid && atomic_get(&input_mode) == INPUT_MODE_TOUCHPAD &&
           (atomic_get(&switches) & SWITCH_SURFACE) && zmk_usb_is_hid_ready() &&
           zmk_usb_get_status() != USB_DC_SUSPEND &&
           zmk_endpoint_get_selected().transport == ZMK_TRANSPORT_USB;
}

int vtp_usb_send(const struct vtp_frame *frame) {
    if (k_sem_take(&endpoint_ready, K_NO_WAIT) != 0 &&
        k_uptime_get() - sent_at < SEND_TIMEOUT_MS) {
        return -EBUSY;
    }

    report = (struct ptp_report){
        .report_id = PTP_REPORT_ID_TOUCH,
        .scan_time = (uint16_t)(k_ticks_to_us_floor64(k_uptime_ticks()) / 100),
        .contact_count = frame->count,
    };
    for (int i = 0; i < frame->count; i++) {
        report.contacts[i] = (struct ptp_contact){
            .flags = PTP_CONFIDENCE | (frame->tip ? PTP_TIP : 0) | (i << PTP_CONTACT_ID_SHIFT),
            .x = frame->x[i],
            .y = frame->y[i],
        };
    }

    sent_at = k_uptime_get();
    int err = hid_int_ep_write(hid, (const uint8_t *)&report, sizeof(report), NULL);
    if (err) {
        LOG_WRN("Touchpad report failed: %d", err);
        k_sem_give(&endpoint_ready);
    }
    return err;
}

static int usb_listener(const zmk_event_t *event) {
    /* The input mode must not survive a bus reset; the host sets it again. */
    if (zmk_usb_get_conn_state() != ZMK_USB_CONN_HID) {
        atomic_set(&input_mode, INPUT_MODE_MOUSE);
        atomic_set(&switches, SWITCH_SURFACE | SWITCH_BUTTON);
    }
    return ZMK_EV_EVENT_BUBBLE;
}

ZMK_LISTENER(virtual_touchpad_usb, usb_listener);
ZMK_SUBSCRIPTION(virtual_touchpad_usb, zmk_usb_conn_state_changed);

static int usb_ptp_init(void) {
    const struct device *dev = device_get_binding(HID_DEVICE_NAME);
    if (!dev) {
        LOG_ERR("%s is unavailable", HID_DEVICE_NAME);
        return -ENODEV;
    }

    usb_hid_register_device(dev, report_descriptor, sizeof(report_descriptor), &ops);
    int err = usb_hid_init(dev);
    if (!err) {
        hid = dev;
    }
    return err;
}

SYS_INIT(usb_ptp_init, APPLICATION, USB_PTP_INIT_PRIORITY);
