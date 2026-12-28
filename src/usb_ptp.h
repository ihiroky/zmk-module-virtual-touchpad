/*
 * Copyright (c) 2026 ihiroky
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include <stdbool.h>

#include "gesture.h"

/* The host enabled touchpad reporting and USB is the selected endpoint. */
bool vtp_usb_ready(void);

/*
 * Report a frame. Returns -EBUSY while the host has not fetched the previous
 * report; the caller has to send the same frame again.
 */
int vtp_usb_send(const struct vtp_frame *frame);
