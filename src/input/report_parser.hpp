/*
 * spacemouse_driver - User space driver for SpaceMouse devices
 * Copyright (C) 2025 Łukasz Kuś
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program. If not, see <https://www.gnu.org/licenses/>.
 */

#pragma once

#include <cstddef>
#include <cstdint>

#include "spacemouse_driver/input_types.hpp"
#include "types/device_types.hpp"

namespace spacemouse_driver {

struct ReportResult {
  Input input;
  bool has_axes = false;
  bool has_buttons = false;
};

/// Applies one HID report to the previous state. A report carries either axes or buttons,
/// so whatever it doesn't contain is kept; unknown and truncated reports change nothing.
ReportResult apply_report(const Input& last, const uint8_t* data, size_t length, const DeviceConfig& config);

}  // namespace spacemouse_driver
