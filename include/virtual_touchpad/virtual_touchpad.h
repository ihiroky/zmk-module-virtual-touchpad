/*
 * Copyright (c) 2026 ihiroky
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include <stdint.h>

/* Turn ball motion into this many virtual fingers until the release. */
void virtual_touchpad_hold(uint8_t fingers);
void virtual_touchpad_release(uint8_t fingers);
