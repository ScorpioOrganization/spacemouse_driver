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

#include "input/input_processor.hpp"

#include "driver/driver_context.hpp"
#include "input/report_parser.hpp"

namespace spacemouse_driver {

InputProcessor::InputProcessor(std::shared_ptr<DriverContext> context)
: _context(context),
  _running(false) {
  _context->logger->debug("InputProcessor initialized");
}

InputProcessor::~InputProcessor() {
  stop();
}

void InputProcessor::start() {
  if (_running) {
    _context->logger->warning("InputProcessor is already running");
    return;
  }

  _running = true;
  _last_poll = std::chrono::steady_clock::now();
  _process_thread = std::thread(
    [this]() {
      process_loop();
    });
  _context->logger->debug("InputProcessor started");
}

void InputProcessor::stop() {
  if (!_running) {
    return;
  }

  _running = false;
  if (_process_thread.joinable()) {
    _process_thread.join();
  }
  _context->logger->debug("InputProcessor stopped");
}

void InputProcessor::set_device(std::shared_ptr<DeviceHandle> device) {
  std::lock_guard<std::mutex> lock(_device_mutex);
  _device = device;
}

void InputProcessor::clear_device() {
  {
    std::lock_guard<std::mutex> lock(_device_mutex);
    _device = nullptr;
  }
  std::lock_guard<std::mutex> lock(_input_mutex);
  _last_input = Input{ };
}

Input InputProcessor::get_latest_input() const {
  std::lock_guard<std::mutex> lock(_input_mutex);
  return _last_input;
}

void InputProcessor::set_error_callback(std::function<void()> callback) {
  std::lock_guard<std::mutex> lock(_callback_mutex);
  _error_callback = callback;
}

std::chrono::milliseconds InputProcessor::time_since_last_poll() const {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
    std::chrono::steady_clock::now() - _last_poll.load());
}

void InputProcessor::set_data_callback(DataCallback callback) {
  std::lock_guard<std::mutex> lock(_callback_mutex);
  _data_callback = callback;
}

void InputProcessor::process_loop() {
  uint8_t buf[BUFFER_SIZE];

  while (_running) {
    _last_poll = std::chrono::steady_clock::now();
    std::shared_ptr<DeviceHandle> current_device;
    {
      std::lock_guard<std::mutex> lock(_device_mutex);
      current_device = _device;
    }

    if (!current_device) {
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
      continue;
    }

    int res = _context->hid_backend->read(current_device, buf, BUFFER_SIZE);

    if (res < 0) {
      _context->logger->debug("Read error from device");
      std::function<void()> callback;
      {
        std::lock_guard<std::mutex> lock(_callback_mutex);
        callback = _error_callback;
      }
      if (callback) { callback(); }
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
      continue;
    }

    if (res == 0) {
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
      continue;
    }

    const auto report = apply_report(
      get_latest_input(), buf, static_cast<size_t>(res), current_device->config);
    if (!report.has_axes && !report.has_buttons) { continue; }
    {
      std::lock_guard<std::mutex> lock(_input_mutex);
      _last_input = report.input;
    }

    DataCallback callback;
    {
      std::lock_guard<std::mutex> lock(_callback_mutex);
      callback = _data_callback;
    }
    if (callback) { callback(report.input, report.has_axes); }
  }
}

}  // namespace spacemouse_driver
