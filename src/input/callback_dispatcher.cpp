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

#include "input/callback_dispatcher.hpp"

#include <exception>
#include <optional>
#include <string>
#include <utility>

#include "driver/driver_context.hpp"

namespace spacemouse_driver {

CallbackDispatcher::CallbackDispatcher(std::shared_ptr<DriverContext> context)
: _context(context),
  _running(false),
  _new_input(false),
  _zero_state_reported(false),
  _instant_callbacks(false) {
  _context->logger->debug("CallbackDispatcher initialized");
}

CallbackDispatcher::~CallbackDispatcher() {
  stop();
}

void CallbackDispatcher::start() {
  if (_running) {
    _context->logger->warning("CallbackDispatcher is already running");
    return;
  }

  _running = true;
  _accept_input = true;
  _prev_input = Input{ };
  _zero_state_reported = false;
  _dispatch_thread = std::thread(
    [this]() {
      _dispatch_thread_id = std::this_thread::get_id();
      dispatch_loop();
      _dispatch_thread_id = std::thread::id{ };
    });
  _context->logger->debug("CallbackDispatcher started");
}

void CallbackDispatcher::stop() {
  {
    std::lock_guard<std::mutex> lock(_input_mutex);
    _running = false;
  }
  _input_cv.notify_all();

  if (_dispatch_thread.joinable()) {
    _dispatch_thread.join();
    _context->logger->debug("CallbackDispatcher stopped");
  }
}

bool CallbackDispatcher::is_dispatch_thread() const {
  return _dispatch_thread_id.load() == std::this_thread::get_id();
}

void CallbackDispatcher::release_all() {
  {
    std::lock_guard<std::mutex> lock(_input_mutex);
    _current_input = Input{ };
    _new_input = true;
    _stick_updated = true;
    _accept_input = false;
  }
  _input_cv.notify_all();
}

void CallbackDispatcher::process_input(const Input& input, bool stick_updated) {
  {
    std::lock_guard<std::mutex> lock(_input_mutex);
    if (!_accept_input) { return; }
    _current_input = input;
    _new_input = true;
    // Reports arriving within one interval are merged, a later button report must not hide the axes
    _stick_updated |= stick_updated;
  }
  if (_instant_callbacks) {
    _input_cv.notify_all();
  }
}

void CallbackDispatcher::process_connection_change(ConnectionState state) {
  {
    std::lock_guard<std::mutex> lock(_input_mutex);
    _connection_changes.push_back(state);
    if (state == ConnectionState::Disconnected) {
      _new_input = false;
      _stick_updated = false;
    }
  }
  _input_cv.notify_all();
}

void CallbackDispatcher::register_connection_callback(std::function<void(ConnectionState)> callback) {
  std::lock_guard<std::mutex> lock(_callback_mutex);
  _connection_callback = callback;
}

void CallbackDispatcher::register_stick_callback(std::function<void(StickInput)> callback) {
  std::lock_guard<std::mutex> lock(_callback_mutex);
  _stick_callback = callback;
}

void CallbackDispatcher::register_button_callback(
  Button button,
  std::function<void(ButtonInput)> callback) {
  std::lock_guard<std::mutex> lock(_callback_mutex);
  _button_callbacks[*magic_enum::enum_index(button)] = callback;
}

void CallbackDispatcher::delete_stick_callback() {
  std::lock_guard<std::mutex> lock(_callback_mutex);
  _stick_callback = nullptr;
}

void CallbackDispatcher::delete_button_callback(Button button) {
  std::lock_guard<std::mutex> lock(_callback_mutex);
  _button_callbacks[*magic_enum::enum_index(button)] = nullptr;
}

void CallbackDispatcher::set_callback_interval(std::chrono::milliseconds interval) {
  _callback_interval = interval;
}

void CallbackDispatcher::set_instant_callbacks(bool enabled) {
  _instant_callbacks = enabled;
}

void CallbackDispatcher::dispatch_loop() {
  bool stopping = false;
  while (!stopping) {
    std::vector<ConnectionState> connection_changes;
    std::optional<Input> input;
    bool stick_updated = false;
    {
      std::unique_lock<std::mutex> lock(_input_mutex);
      _input_cv.wait_for(
        lock, _callback_interval.load(), [this] {
          return !_running || !_connection_changes.empty() ||
          (_new_input && (_instant_callbacks || !_accept_input));
        });
      stopping = !_running;
      connection_changes.swap(_connection_changes);
      if (_new_input) {
        input = _current_input;
        _new_input = false;
        stick_updated = std::exchange(_stick_updated, false);
      }
    }

    for (const auto state : connection_changes) {
      if (state == ConnectionState::Disconnected) { dispatch_input(Input{ }, true); }
      invoke(_connection_callback, state);
    }
    if (input) { dispatch_input(*input, stick_updated); }
  }
}

void CallbackDispatcher::dispatch_input(const Input& input, bool stick_updated) {
  for (size_t i = 0; i < ButtonCount; ++i) {
    if (input.buttons[i] != _prev_input.buttons[i]) {
      invoke(_button_callbacks[i], input.buttons[i]);
    }
  }

  _prev_input = input;

  if (!stick_updated) { return; }
  const bool neutral = input.stick == StickInput{ };
  if (!neutral || !_zero_state_reported) {
    invoke(_stick_callback, input.stick);
  }
  _zero_state_reported = neutral;
}

template<typename T>
void CallbackDispatcher::invoke(const std::function<void(T)>& registered, const T& value) {
  std::function<void(T)> callback;
  {
    std::lock_guard<std::mutex> lock(_callback_mutex);
    callback = registered;
  }
  if (!callback) { return; }

  try {
    callback(value);
  } catch (const std::exception& e) {
    _context->logger->error(std::string("Callback threw an exception: ") + e.what());
  } catch (...) {
    _context->logger->error("Callback threw an unknown exception");
  }
}

}  // namespace spacemouse_driver
