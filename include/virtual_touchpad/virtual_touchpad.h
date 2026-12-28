/*
 * Copyright (c) 2026 ihiroky
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include <stdint.h>

/*
 * Turn ball motion into a gesture until the release. mode is one of the values in
 * dt-bindings/virtual_touchpad/virtual_touchpad.h; unsupported ones do nothing.
 */
void virtual_touchpad_hold(uint32_t mode);
void virtual_touchpad_release(uint32_t mode);
