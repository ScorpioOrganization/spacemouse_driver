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

#include "input/report_parser.hpp"

#include <variant>

namespace spacemouse_driver {

ReportResult apply_report(const Input& last, const uint8_t* data, size_t length, const DeviceConfig& config) {
  ReportResult result{ last };
  if (length == 0) { return result; }

  for (size_t i = 0; i < AxisCount; ++i) {
    const auto& mapping = config.axis_mappings[i];
    if (mapping.report_id != data[0]) { continue; }
    const auto raw = mapping.parse(data, length);
    if (!raw) { return { last }; }
    result.has_axes = true;
    result.input.stick.axis[i] = static_cast<double>(*raw) / config.axis_div;
  }

  for (size_t i = 0; i < ButtonCount; ++i) {
    const auto& mapping = config.button_mappings[i];
    if (!mapping) { continue; }
    const auto pressed = std::visit([&](const auto& m) { return m.parse(data, length); }, *mapping);
    if (pressed) {
      result.has_buttons = true;
      result.input.buttons[i] = *pressed;
    }
  }
  return result;
}

}  // namespace spacemouse_driver
