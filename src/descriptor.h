/*
 * Copyright (c) 2026 ihiroky
 *
 * SPDX-License-Identifier: MIT
 *
 * Report descriptor after Microsoft's Windows Precision Touchpad sample, with
 * five contacts and metric units. It has no Zephyr dependency (see tests).
 */

#pragma once

#include <stdint.h>

#include "gesture.h"

#define PTP_REPORT_ID_TOUCH 0x01
#define PTP_REPORT_ID_CAPS 0x02
#define PTP_REPORT_ID_HQA 0x03
#define PTP_REPORT_ID_INPUT_MODE 0x04
#define PTP_REPORT_ID_SWITCHES 0x05

#define PTP_CONFIDENCE 0x01
#define PTP_TIP 0x02
#define PTP_CONTACT_ID_SHIFT 2

struct ptp_contact {
    uint8_t flags; /* confidence, tip, 3-bit contact ID */
    uint16_t x;
    uint16_t y;
} __attribute__((packed));

struct ptp_report {
    uint8_t report_id;
    struct ptp_contact contacts[VTP_MAX_CONTACTS];
    uint16_t scan_time; /* 100 us */
    uint8_t contact_count;
    uint8_t buttons;
} __attribute__((packed));

#define PTP_LE16(v) ((v) & 0xFF), (((v) >> 8) & 0xFF)

/* Positions are in 0.01 mm; the physical unit is cm with exponent -3. */
#define PTP_FINGER(width, height)                                                                  \
    0x05, 0x0D,                             /* Usage Page (Digitizers) */                          \
        0x09, 0x22,                         /* Usage (Finger) */                                   \
        0xA1, 0x02,                         /* Collection (Logical) */                             \
        0x15, 0x00, 0x25, 0x01,             /*   Logical 0..1 */                                   \
        0x09, 0x47, 0x09, 0x42,             /*   Usage (Confidence, Tip Switch) */                 \
        0x75, 0x01, 0x95, 0x02, 0x81, 0x02, /*   Input 2 x 1 bit */                                \
        0x25, 0x04, 0x09, 0x51,             /*   Logical max 4, Usage (Contact ID) */              \
        0x75, 0x03, 0x95, 0x01, 0x81, 0x02, /*   Input 1 x 3 bits */                               \
        0x81, 0x03,                         /*   Input 3 bits padding */                           \
        0x05, 0x01,                         /*   Usage Page (Generic Desktop) */                   \
        0x75, 0x10, 0x55, 0x0D, 0x65, 0x11, /*   16 bits, exponent -3, cm */                       \
        0x35, 0x00,                         /*   Physical min 0 */                                 \
        0x26, PTP_LE16(width), 0x46, PTP_LE16(width), 0x09, 0x30, 0x81, 0x02,   /* X */            \
        0x26, PTP_LE16(height), 0x46, PTP_LE16(height), 0x09, 0x31, 0x81, 0x02, /* Y */            \
        0xC0

#define PTP_REPORT_DESCRIPTOR(width, height)                                                       \
    {                                                                                              \
        0x05, 0x0D, 0x09, 0x05, 0xA1, 0x01, /* Touch Pad application collection */                 \
        0x85, PTP_REPORT_ID_TOUCH,                                                                 \
        PTP_FINGER(width, height), PTP_FINGER(width, height), PTP_FINGER(width, height),           \
        PTP_FINGER(width, height), PTP_FINGER(width, height),                                      \
        0x05, 0x0D, 0x55, 0x0C, 0x66, 0x01, 0x10,           /* exponent -4, seconds */             \
        0x47, 0xFF, 0xFF, 0x00, 0x00, 0x27, 0xFF, 0xFF, 0x00, 0x00,                                \
        0x75, 0x10, 0x95, 0x01, 0x09, 0x56, 0x81, 0x02,     /* Scan Time */                        \
        0x55, 0x00, 0x65, 0x00, 0x45, 0x00,                 /* no unit */                          \
        0x25, 0x7F, 0x75, 0x08, 0x09, 0x54, 0x81, 0x02,     /* Contact Count */                    \
        0x05, 0x09, 0x09, 0x01, 0x25, 0x01, /* Button 1; a click-pad has no others */              \
        0x75, 0x01, 0x95, 0x01, 0x81, 0x02, 0x95, 0x07, 0x81, 0x03,                                \
        0x05, 0x0D, 0x85, PTP_REPORT_ID_CAPS,                                                      \
        0x09, 0x55, 0x09, 0x59, 0x25, 0x0F,                 /* Contact Count Max, Pad Type */      \
        0x75, 0x04, 0x95, 0x02, 0xB1, 0x02,                                                        \
        0x06, 0x00, 0xFF, 0x85, PTP_REPORT_ID_HQA,          /* certification status */             \
        0x09, 0xC5, 0x26, 0xFF, 0x00, 0x75, 0x08, 0x96, 0x00, 0x01, 0xB1, 0x02,                    \
        0xC0,                                                                                      \
        0x05, 0x0D, 0x09, 0x0E, 0xA1, 0x01, /* Configuration application collection */             \
        0x85, PTP_REPORT_ID_INPUT_MODE, 0x09, 0x22, 0xA1, 0x02,                                    \
        0x09, 0x52, 0x25, 0x0A, 0x75, 0x08, 0x95, 0x01, 0xB1, 0x02, /* Input Mode */               \
        0xC0,                                                                                      \
        0x09, 0x22, 0xA1, 0x00, 0x85, PTP_REPORT_ID_SWITCHES,                                      \
        0x09, 0x57, 0x09, 0x58, 0x25, 0x01,                 /* Surface and Button Switch */        \
        0x75, 0x01, 0x95, 0x02, 0xB1, 0x02, 0x95, 0x06, 0xB1, 0x03,                                \
        0xC0, 0xC0,                                                                                \
    }
