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

#include "spacemouse_driver/driver.hpp"

#include <string>

#include "driver/driver_context.hpp"
#include "connection/connection_manager.hpp"
#include "input/input_processor.hpp"
#include "input/callback_dispatcher.hpp"

namespace spacemouse_driver {

Driver::Driver(
  std::shared_ptr<DriverContext> context,
  std::shared_ptr<ConnectionMethod> conn_method)
: _context(context),
  _running(false) {
  _connection_manager = std::make_unique<ConnectionManager>(context, conn_method);
  _input_processor = std::make_unique<InputProcessor>(context);
  _callback_dispatcher = std::make_unique<CallbackDispatcher>(context);

  _connection_manager->set_state_change_callback(
    std::bind(
      &Driver::on_connection_state_change, this, std::placeholders::_1,
      std::placeholders::_2)
  );

  _input_processor->set_data_callback(
    std::bind(&Driver::on_new_input, this, std::placeholders::_1, std::placeholders::_2)
  );

  _context->logger->debug("Driver initialized successfully");
}

Driver::~Driver() {
  stop();
}

void Driver::run() {
  if (!check_not_in_callback("run")) { return; }
  std::lock_guard<std::mutex> lock(_lifecycle_mutex);
  if (_running) {
    _context->logger->warning("Driver is already running.");
    return;
  }
  _running = true;

  _callback_dispatcher->start();
  _input_processor->start();
  _connection_manager->start();

  _context->logger->log("Driver started");
}

void Driver::stop() {
  if (!check_not_in_callback("stop")) { return; }
  std::lock_guard<std::mutex> lock(_lifecycle_mutex);
  if (!_running) {
    _context->logger->debug("Driver is not running.");
    return;
  }

  // The dispatcher goes last: it still has to report the release of everything held
  _input_processor->stop();
  _connection_manager->stop();
  _callback_dispatcher->stop();
  _running = false;

  _context->logger->log("Driver stopped");
}

bool Driver::check_not_in_callback(const char* method) const {
  if (!_callback_dispatcher->is_dispatch_thread()) { return true; }
  _context->logger->error(std::string("Driver::") + method + "() ignored: it can't be called from a callback");
  return false;
}

Input Driver::read_input() const {
  return _input_processor->get_latest_input();
}

void Driver::register_stick_callback(std::function<void(StickInput)> callback) {
  _callback_dispatcher->register_stick_callback(callback);
}

void Driver::register_button_callback(Button button, std::function<void(ButtonInput)> callback) {
  _callback_dispatcher->register_button_callback(button, callback);
}

void Driver::register_connection_callback(std::function<void(ConnectionState)> callback) {
  _callback_dispatcher->register_connection_callback(callback);
}

void Driver::delete_stick_callback() {
  _callback_dispatcher->delete_stick_callback();
}

void Driver::delete_button_callback(Button button) {
  _callback_dispatcher->delete_button_callback(button);
}

void Driver::set_callback_interval(std::chrono::milliseconds interval) {
  _callback_dispatcher->set_callback_interval(interval);
}

void Driver::set_connection_retry_interval(std::chrono::milliseconds interval) {
  _connection_manager->set_connect_retry_interval(interval);
}

void Driver::set_instant_callbacks(bool enabled) {
  _callback_dispatcher->set_instant_callbacks(enabled);
}

ConnectionState Driver::get_connection_state() const {
  return _connection_manager->get_state();
}

std::chrono::milliseconds Driver::time_since_last_poll() const {
  return _input_processor->time_since_last_poll();
}

std::optional<Model> Driver::get_connected_model() const {
  return _connection_manager->get_connected_model();
}

void Driver::on_connection_state_change(ConnectionState state, std::shared_ptr<DeviceHandle> device) {
  if (state == ConnectionState::Connected) {
    _input_processor->set_device(device);
  } else {
    _input_processor->clear_device();
  }
  _callback_dispatcher->process_connection_change(state);
}

void Driver::on_new_input(const Input& input, bool error) {
  // Input error = device disconnected
  if (error) {
    _context->logger->debug("Failed to read input data from the device, disconnecting");
    _connection_manager->disconnect();
    return;
  }

  _callback_dispatcher->process_input(input);
}

}  // namespace spacemouse_driver
