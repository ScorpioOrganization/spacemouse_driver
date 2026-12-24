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

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <iterator>
#include <new>
#include <utility>
#include <vector>

#include "device/device_registry.hpp"
#include "input/report_parser.hpp"

namespace spacemouse_driver::test {

using Report = std::vector<uint8_t>;

const DeviceConfig ENTERPRISE = *DeviceRegistry::get(0x256f, 0xc633);
const DeviceConfig WIRELESS = *DeviceRegistry::get(0x256f, 0xc63a);

Input held_state() {
  Input input;
  input.stick = { 0.1, -0.2, 0.3, -0.4, 0.5, -0.6 };
  input.buttons[0] = true;
  return input;
}

Input parse(const Input& last, const Report& report, const DeviceConfig& config = ENTERPRISE) {
  return apply_report(last, report.data(), report.size(), config).input;
}

TEST(ReportParserTest, DefaultInputIsNeutral) {
  // Reuses dirty memory, so members without an initializer would show up
  alignas(Input) unsigned char memory[sizeof(Input)];
  std::fill(std::begin(memory), std::end(memory), 0x01);
  const Input* input = new (memory) Input;
  EXPECT_EQ(input->stick, (StickInput{ 0, 0, 0, 0, 0, 0 }));
  EXPECT_EQ(input->buttons, (std::array<ButtonInput, ButtonCount>{ }));
}

TEST(ReportParserTest, AxesAreScaledSignedAndInverted) {
  const Input input = parse({ }, { 0x01, 0x5e, 0x01, 0xaf, 0x00, 0x51, 0xff, 0xa2, 0xfe, 0x00, 0x00, 0xa2, 0xfe });
  EXPECT_EQ(input.stick, (StickInput{ 1.0, -0.5, 0.5, 1.0, 0.0, -1.0 }));
}

TEST(ReportParserTest, MostNegativeValueKeepsItsSignWhenInverted) {
  const Input input = parse({ }, { 0x01, 0, 0, 0x00, 0x80, 0, 0, 0, 0, 0, 0, 0, 0 });
  EXPECT_DOUBLE_EQ(input[Axis::LinearY], 32768.0 / 350.0);
}

TEST(ReportParserTest, AxisReportKeepsButtons) {
  const Input input = parse(held_state(), Report{ 0x01, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 });
  EXPECT_EQ(input.stick, StickInput{ });
  EXPECT_TRUE(input[Button::Button1]);
}

TEST(ReportParserTest, ButtonReportKeepsAxes) {
  const Input input = parse(held_state(), { 0x1c, 0x0e, 0, 0x01, 0, 0, 0, 0, 0, 0, 0, 0, 0 });
  EXPECT_EQ(input.stick, held_state().stick);
  EXPECT_FALSE(input[Button::Button1]);
  EXPECT_TRUE(input[Button::Button2]);
  EXPECT_TRUE(input[Button::Menu]);
}

TEST(ReportParserTest, ButtonCodeIsNotMatchedInTheHighByte) {
  EXPECT_FALSE(parse({ }, { 0x1c, 0x00, 0x01, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 })[Button::Menu]);
}

TEST(ReportParserTest, UnknownAndTruncatedReportsChangeNothing) {
  const std::vector<Report> reports = {
    { }, { 0x01 }, { 0x1c },
    { 0x03, 0x00, 0x10, 0x00, 0x00 },
    { 0x42, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12 },
    { 0x01, 0x5e, 0x01, 0, 0, 0, 0 },
    { 0x01, 0x5e, 0x01, 0, 0, 0, 0, 0, 0, 0, 0, 0 },
    { 0x1c, 0x0e, 0, 0, 0, 0, 0 },
  };
  for (const auto& report : reports) {
    EXPECT_EQ(parse(held_state(), report), held_state()) << "report size " << report.size();
  }
}

TEST(ReportParserTest, TellsWhatTheReportContained) {
  auto content = [](const Report& report) {
      const auto result = apply_report({ }, report.data(), report.size(), ENTERPRISE);
      return std::make_pair(result.has_axes, result.has_buttons);
    };
  EXPECT_EQ(content({ 0x01, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }), std::make_pair(true, false));
  EXPECT_EQ(content({ 0x1c, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }), std::make_pair(false, true));
  EXPECT_EQ(content({ 0x01, 0, 0, 0, 0, 0, 0 }), std::make_pair(false, false));
  EXPECT_EQ(content({ 0x03, 0, 0, 0, 0 }), std::make_pair(false, false));
}

TEST(ReportParserTest, WirelessButtonsAreBits) {
  const Input pressed = parse(held_state(), { 0x03, 0x02 }, WIRELESS);
  EXPECT_EQ(pressed.stick, held_state().stick);
  EXPECT_FALSE(pressed[Button::Button1]);
  EXPECT_TRUE(pressed[Button::Button2]);
  EXPECT_EQ(parse(held_state(), { 0x03 }, WIRELESS), held_state());
}

}  // namespace spacemouse_driver::test
