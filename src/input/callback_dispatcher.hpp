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

#include <memory>
#include <atomic>
#include <thread>
#include <functional>
#include <chrono>
#include <mutex>
#include <condition_variable>
#include <array>
#include <vector>

#include "spacemouse_driver/connection_state.hpp"
#include "spacemouse_driver/input_types.hpp"

namespace spacemouse_driver {

struct DriverContext;

class CallbackDispatcher
{
public:
  explicit CallbackDispatcher(std::shared_ptr<DriverContext> context);
  ~CallbackDispatcher();

  // Thread control
  void start();
  void stop();

  // Process new input data
  void process_input(const Input& input, bool stick_updated);

  // Reports everything as released and ignores input until the next start
  void release_all();

  // Reported in order; a disconnect first releases all buttons and the stick
  void process_connection_change(ConnectionState state);

  bool is_dispatch_thread() const;

  // Callback registration
  void register_stick_callback(std::function<void(StickInput)> callback);
  void register_button_callback(Button button, std::function<void(ButtonInput)> callback);
  void register_connection_callback(std::function<void(ConnectionState)> callback);
  void delete_stick_callback();
  void delete_button_callback(Button button);

  // Config
  void set_callback_interval(std::chrono::milliseconds interval);
  void set_instant_callbacks(bool enabled);

private:
  std::shared_ptr<DriverContext> _context;
  std::atomic<bool> _running;
  std::thread _dispatch_thread;
  std::atomic<std::thread::id> _dispatch_thread_id{ };

  // Callback handling
  std::mutex _callback_mutex;
  std::function<void(StickInput)> _stick_callback;
  std::array<std::function<void(ButtonInput)>, ButtonCount> _button_callbacks;
  std::function<void(ConnectionState)> _connection_callback;

  // Input data
  std::mutex _input_mutex;
  Input _current_input;
  Input _prev_input;
  std::vector<ConnectionState> _connection_changes;
  std::condition_variable _input_cv;
  bool _new_input;
  bool _stick_updated = false;
  bool _accept_input = true;
  bool _zero_state_reported;

  // Config
  std::atomic<std::chrono::milliseconds> _callback_interval{ std::chrono::milliseconds(20) };
  std::atomic_bool _instant_callbacks;

  // Main dispatch loop
  void dispatch_loop();

  // Helpers
  void dispatch_input(const Input& input, bool stick_updated);
  template<typename T>
  void invoke(const std::function<void(T)>& registered, const T& value);
};

}  // namespace spacemouse_driver
