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
#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <utility>
#include <vector>

#include "connection/connection_manager.hpp"
#include "connection/connection_method.hpp"
#include "driver/driver_context.hpp"
#include "fake_hid_backend.hpp"
#include "input/callback_dispatcher.hpp"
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

TEST_F(DriverTest, UnplugReleasesEverythingAndReplugDeliversInput) {
  ASSERT_TRUE(connect());
  for (int i = 0; i < 20; ++i) {
    usb->send(STICK_HELD);
    usb->send(BUTTON1_CODE_DOWN);
    ASSERT_TRUE(eventually([this] {
        const auto input = driver->read_input();
        return input.stick == STICK_HELD_VALUE && input[Button::Button1];
      })) << "no input after reconnect " << i;
    ASSERT_TRUE(eventually([this, i] { return seen_presses().size() == 2u * static_cast<size_t>(i) + 1; }));

    usb->set_plugged(false);
    ASSERT_TRUE(eventually([this, i] { return seen_presses().size() == 2u * static_cast<size_t>(i) + 2; }));
    EXPECT_FALSE(seen_presses().back());
    ASSERT_TRUE(eventually([this] { return seen_sticks().back() == StickInput{ }; }));
    EXPECT_EQ(driver->read_input(), Input{ });
    usb->set_plugged(true);
  }
  EXPECT_LE(usb->get(&FakeUsb::open_handles), 1);
}

// A retry interval of zero makes the connect thread race the disconnect that is still in progress
TEST_F(DriverTest, ImmediateReconnectNeverLosesTheDevice) {
  driver->set_connection_retry_interval(0ms);
  ASSERT_TRUE(connect());
  for (int i = 1; i <= 300; ++i) {
    ASSERT_TRUE(usb->glitch(2s)) << "not reopened, round " << i;
    // A value of its own for every round, so an old one can't pass for new input
    const auto low = static_cast<uint8_t>(i & 0xff), high = static_cast<uint8_t>(i >> 8);
    usb->send({ 0x01, low, high, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 });
    ASSERT_TRUE(eventually([this, i] { return driver->read_input()[Axis::LinearX] == i / 350.0; }))
      << "input lost, round " << i;
  }
}

TEST_F(DriverTest, StickCallbackNeedsNewAxisData) {
  ASSERT_TRUE(connect());
  usb->send(STICK_HELD);
  ASSERT_TRUE(eventually([this] { return seen_sticks().size() == 1; }));

  for (const Report& report : { BUTTON1_BITS_DOWN, BUTTON1_CODE_DOWN, Report{ 0x42, 1 }, Report{ 0x01, 1 } }) {
    usb->send(report);
    std::this_thread::sleep_for(20ms);
  }
  EXPECT_EQ(seen_presses(), (std::vector<bool>{ true }));
  EXPECT_EQ(seen_sticks().size(), 1u);
}

TEST_F(DriverTest, AxesAreNotHiddenByAButtonReportInTheSameInterval) {
  driver->set_callback_interval(100ms);
  ASSERT_TRUE(connect());
  usb->send(STICK_HELD);
  usb->send(BUTTON1_CODE_DOWN);
  ASSERT_TRUE(eventually([this] { return seen_presses().size() == 1; }));
  ASSERT_TRUE(eventually([this] { return !seen_sticks().empty(); }));
  EXPECT_EQ(seen_sticks().front(), STICK_HELD_VALUE);
}

TEST_F(DriverTest, PendingInputIsDroppedOnUnplug) {
  driver->set_callback_interval(200ms);
  ASSERT_TRUE(connect());
  usb->send(STICK_HELD);
  usb->send(BUTTON1_CODE_DOWN);
  ASSERT_TRUE(eventually([this] { return driver->read_input()[Button::Button1]; }));
  usb->set_plugged(false);
  std::this_thread::sleep_for(500ms);
  ASSERT_FALSE(seen_sticks().empty());
  EXPECT_EQ(seen_sticks().back(), StickInput{ });
  EXPECT_TRUE(seen_presses().empty() || !seen_presses().back());
}

TEST_F(DriverTest, StopReleasesBeforeAStuckReadReturns) {
  ASSERT_TRUE(connect());
  usb->send(STICK_HELD);
  usb->send(BUTTON1_CODE_DOWN);
  ASSERT_TRUE(eventually([this] { return seen_presses().size() == 1 && !seen_sticks().empty(); }));
  usb->set(&FakeUsb::stalled, true);
  std::this_thread::sleep_for(50ms);

  std::thread stopper([this] { driver->stop(); });
  EXPECT_TRUE(eventually([this] {
      return seen_presses() == std::vector<bool>{ true, false } && seen_sticks().back() == StickInput{ };
    }, 500ms));
  // The stuck read returns with a report from before the stop
  usb->send({ 0x01, 0x64, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 });
  usb->set(&FakeUsb::stalled, false);
  stopper.join();
  EXPECT_EQ(driver->read_input(), Input{ });
  EXPECT_EQ(seen_presses(), (std::vector<bool>{ true, false }));
  EXPECT_EQ(std::count(sticks.begin(), sticks.end(), StickInput{ 100 / 350.0, 0, 0, 0, 0, 0 }), 0);
}

// Holds the disconnect notification open, so a reconnect always tries to overtake it
TEST(ConnectionManagerTest, ReconnectWaitsForTheWholeDisconnect) {
  auto usb = std::make_shared<FakeUsb>();
  auto context = std::make_shared<DriverContext>(
    std::make_unique<FakeHidBackend>(usb), std::make_unique<ConsoleLogger>());
  context->logger->set_log_level(LogLevel::Error);
  ConnectionManager manager(context, std::make_shared<AnyModelConnectionMethod>());
  manager.set_connect_retry_interval(0ms);
  std::mutex mutex;
  std::vector<ConnectionState> finished;
  manager.set_state_change_callback([&](ConnectionState state, std::shared_ptr<DeviceHandle>) {
      if (state == ConnectionState::Disconnected) { std::this_thread::sleep_for(100ms); }
      std::lock_guard<std::mutex> lock(mutex);
      finished.push_back(state);
    });
  const auto finished_count = [&] {
      std::lock_guard<std::mutex> lock(mutex);
      return finished.size();
    };

  manager.start();
  ASSERT_TRUE(eventually([&] { return finished_count() == 1; }));
  manager.disconnect();
  ASSERT_TRUE(eventually([&] { return finished_count() == 3; }));
  EXPECT_EQ(finished, (std::vector<ConnectionState>{
      ConnectionState::Connected, ConnectionState::Disconnected, ConnectionState::Connected }));
  EXPECT_EQ(usb->get(&FakeUsb::open_handles), 1);
  manager.stop();
}

TEST(CallbackDispatcherTest, IgnoresInputAfterReleaseAll) {
  auto context = std::make_shared<DriverContext>(
    std::make_unique<FakeHidBackend>(std::make_shared<FakeUsb>()), std::make_unique<ConsoleLogger>());
  context->logger->set_log_level(LogLevel::Error);
  CallbackDispatcher dispatcher(context);
  dispatcher.set_callback_interval(1ms);
  std::atomic<int> held{ 0 };
  dispatcher.register_stick_callback([&held](StickInput input) { held += input != StickInput{ }; });
  Input input;
  input.stick = STICK_HELD_VALUE;

  dispatcher.start();
  dispatcher.release_all();
  dispatcher.process_input(input, true);
  std::this_thread::sleep_for(50ms);
  EXPECT_EQ(held, 0);
  dispatcher.stop();

  dispatcher.start();
  dispatcher.process_input(input, true);
  EXPECT_TRUE(eventually([&held] { return held == 1; }));
  dispatcher.stop();
}

TEST_F(DriverTest, ModelListFallsBackToTheNextDevice) {
  usb->set(&FakeUsb::second_device, true);
  usb->set(&FakeUsb::first_open_fails, true);
  auto context = std::make_shared<DriverContext>(
    std::make_unique<FakeHidBackend>(usb), std::make_unique<ConsoleLogger>());
  context->logger->set_log_level(LogLevel::Error);
  ModelListConnectionMethod method({ Model::SpaceMouseEnterprise });
  auto device = method.connect(context);
  ASSERT_TRUE(device);
  EXPECT_EQ(device->path, "/dev/fake2");
}

TEST_F(DriverTest, ConnectionCallbackFollowsTheRelease) {
  std::vector<std::pair<ConnectionState, StickInput>> changes;
  driver->register_connection_callback([this, &changes](ConnectionState state) {
      std::lock_guard<std::mutex> lock(mutex);
      changes.emplace_back(state, sticks.empty() ? StickInput{ } : sticks.back());
    });
  auto count = [this, &changes] {
      std::lock_guard<std::mutex> lock(mutex);
      return changes.size();
    };

  ASSERT_TRUE(connect());
  usb->send(STICK_HELD);
  ASSERT_TRUE(eventually([this] { return !seen_sticks().empty() && seen_sticks().back() == STICK_HELD_VALUE; }));
  usb->set_plugged(false);
  ASSERT_TRUE(eventually([&count] { return count() == 2; }));
  usb->set_plugged(true);
  ASSERT_TRUE(eventually([&count] { return count() == 3; }));
  driver->stop();

  const std::vector<std::pair<ConnectionState, StickInput>> expected = {
    { ConnectionState::Connected, { } }, { ConnectionState::Disconnected, { } },
    { ConnectionState::Connected, { } }, { ConnectionState::Disconnected, { } },
  };
  EXPECT_EQ(changes, expected);
}

TEST_F(DriverTest, PollTimeGrowsOnlyWhenReadingIsStuck) {
  usb->set_plugged(false);
  driver->run();
  std::this_thread::sleep_for(300ms);
  EXPECT_LT(driver->time_since_last_poll(), 200ms);
  usb->set_plugged(true);
  ASSERT_TRUE(eventually([this] { return driver->get_connection_state() == ConnectionState::Connected; }));
  std::this_thread::sleep_for(300ms);
  EXPECT_LT(driver->time_since_last_poll(), 200ms);

  usb->set(&FakeUsb::stalled, true);
  EXPECT_TRUE(eventually([this] { return driver->time_since_last_poll() > 300ms; }));
  usb->set(&FakeUsb::stalled, false);
  EXPECT_TRUE(eventually([this] { return driver->time_since_last_poll() < 200ms; }));
}

TEST_F(DriverTest, KeepsRetryingWhenOpenFails) {
  usb->set(&FakeUsb::open_fails, true);
  driver->run();
  std::this_thread::sleep_for(50ms);
  EXPECT_EQ(driver->get_connection_state(), ConnectionState::Disconnected);
  usb->set(&FakeUsb::open_fails, false);
  EXPECT_TRUE(eventually([this] { return driver->get_connection_state() == ConnectionState::Connected; }));
}

TEST_F(DriverTest, StopReleasesHeldInput) {
  ASSERT_TRUE(connect());
  usb->send(STICK_HELD);
  usb->send(BUTTON1_CODE_DOWN);
  ASSERT_TRUE(eventually([this] { return seen_presses().size() == 1 && !seen_sticks().empty(); }));

  driver->stop();
  EXPECT_EQ(seen_presses(), (std::vector<bool>{ true, false }));
  EXPECT_EQ(seen_sticks().back(), StickInput{ });
  EXPECT_EQ(usb->get(&FakeUsb::open_handles), 0);

  ASSERT_TRUE(connect());
  usb->send(STICK_HELD);
  EXPECT_TRUE(eventually([this] { return seen_sticks().back() == STICK_HELD_VALUE; }));
}

TEST_F(DriverTest, StopIsPromptAndSafeInAnyPhase) {
  driver->set_connection_retry_interval(10s);
  usb->set_plugged(false);
  driver->run();
  std::this_thread::sleep_for(20ms);
  const auto start = std::chrono::steady_clock::now();
  driver->stop();
  EXPECT_LT(std::chrono::steady_clock::now() - start, 500ms);

  driver->set_connection_retry_interval(0ms);
  usb->set_plugged(true);
  for (int i = 0; i < 50; ++i) {
    driver->run();
    std::this_thread::sleep_for(std::chrono::microseconds(100 * i));
    driver->stop();
    ASSERT_EQ(usb->get(&FakeUsb::open_handles), 0);
  }
}

TEST_F(DriverTest, ConcurrentRunAndStop) {
  std::vector<std::thread> threads;
  for (int t = 0; t < 4; ++t) {
    threads.emplace_back([this] {
        for (int i = 0; i < 20; ++i) {
          driver->run();
          driver->stop();
        }
      });
  }
  for (auto& thread : threads) {
    thread.join();
  }
  driver->stop();
  EXPECT_EQ(usb->get(&FakeUsb::open_handles), 0);
}

TEST_F(DriverTest, ThrowingCallbackDoesNotStopTheDriver) {
  driver->register_button_callback(Button::Button1, [](ButtonInput) { throw std::runtime_error("user bug"); });
  ASSERT_TRUE(connect());
  usb->send(BUTTON1_CODE_DOWN);
  usb->send(STICK_HELD);
  EXPECT_TRUE(eventually([this] { return !seen_sticks().empty() && seen_sticks().back() == STICK_HELD_VALUE; }));
}

TEST_F(DriverTest, StopFromCallbackIsRefused) {
  std::atomic<bool> called{ false };
  driver->register_button_callback(Button::Button1, [this, &called](ButtonInput) {
      driver->stop();
      called = true;
    });
  ASSERT_TRUE(connect());
  usb->send(BUTTON1_CODE_DOWN);
  EXPECT_TRUE(eventually([&called] { return called.load(); }));
  EXPECT_EQ(driver->get_connection_state(), ConnectionState::Connected);
  driver->stop();
}

}  // namespace spacemouse_driver::test
