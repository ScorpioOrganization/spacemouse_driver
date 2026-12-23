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

#include <chrono>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

#include "connection/connection_method.hpp"
#include "driver/driver_context.hpp"
#include "fake_hid_backend.hpp"
#include "spacemouse_driver/spacemouse_driver.hpp"

namespace spacemouse_driver::test {

using std::chrono_literals::operator""ms;
using std::chrono_literals::operator""s;

// Captured from a SpaceMouse Enterprise: Button1 pressed and released
const Report BUTTON1_BITS_DOWN{ 0x03, 0x00, 0x10, 0x00, 0x00 };
const Report BUTTON1_CODE_DOWN{ 0x1c, 0x0d, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
const Report BUTTON1_BITS_UP{ 0x03, 0x00, 0x00, 0x00, 0x00 };
const Report BUTTON1_CODE_UP{ 0x1c, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
// Raw axes 350, 0, 0, 0, 0, -175
const Report STICK_HELD{ 0x01, 0x5e, 0x01, 0, 0, 0, 0, 0, 0, 0, 0, 0x51, 0xff };
const StickInput STICK_HELD_VALUE{ 1.0, 0, 0, 0, 0, -0.5 };

bool eventually(const std::function<bool()>& condition, std::chrono::milliseconds timeout = 2s) {
  const auto deadline = std::chrono::steady_clock::now() + timeout;
  while (std::chrono::steady_clock::now() < deadline) {
    if (condition()) { return true; }
    std::this_thread::sleep_for(1ms);
  }
  return condition();
}

class DriverTest : public testing::Test {
protected:
  void SetUp() override {
    auto context = std::make_shared<DriverContext>(
      std::make_unique<FakeHidBackend>(usb), std::make_unique<ConsoleLogger>());
    context->logger->set_log_level(LogLevel::Error);
    driver = std::make_unique<Driver>(context, std::make_shared<AnyModelConnectionMethod>());
    driver->set_connection_retry_interval(5ms);
    driver->set_callback_interval(2ms);
    driver->register_stick_callback([this](StickInput input) {
        std::lock_guard<std::mutex> lock(mutex);
        sticks.push_back(input);
      });
    driver->register_button_callback(Button::Button1, [this](ButtonInput pressed) {
        std::lock_guard<std::mutex> lock(mutex);
        presses.push_back(pressed);
      });
  }

  bool connect() {
    driver->run();
    return eventually([this] { return driver->get_connection_state() == ConnectionState::Connected; });
  }

  std::vector<StickInput> seen_sticks() {
    std::lock_guard<std::mutex> lock(mutex);
    return sticks;
  }

  std::vector<bool> seen_presses() {
    std::lock_guard<std::mutex> lock(mutex);
    return presses;
  }

  std::shared_ptr<FakeUsb> usb = std::make_shared<FakeUsb>();
  std::mutex mutex;
  std::vector<StickInput> sticks;
  std::vector<bool> presses;
  std::unique_ptr<Driver> driver;
};

TEST_F(DriverTest, ButtonTapKeepsHeldStick) {
  ASSERT_TRUE(connect());
  usb->send(STICK_HELD);
  ASSERT_TRUE(eventually([this] { return driver->read_input().stick == STICK_HELD_VALUE; }));

  for (const auto& report : { BUTTON1_BITS_DOWN, BUTTON1_CODE_DOWN }) {
    usb->send(report);
    std::this_thread::sleep_for(20ms);
    EXPECT_EQ(driver->read_input().stick, STICK_HELD_VALUE);
  }
  EXPECT_TRUE(driver->read_input()[Button::Button1]);

  for (const auto& report : { BUTTON1_BITS_UP, BUTTON1_CODE_UP }) {
    usb->send(report);
    std::this_thread::sleep_for(20ms);
    EXPECT_EQ(driver->read_input().stick, STICK_HELD_VALUE);
  }
  EXPECT_FALSE(driver->read_input()[Button::Button1]);

  for (const auto& stick : seen_sticks()) {
    EXPECT_EQ(stick, STICK_HELD_VALUE);
  }
  EXPECT_EQ(seen_presses(), (std::vector<bool>{ true, false }));
}

}  // namespace spacemouse_driver::test
