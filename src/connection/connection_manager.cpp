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

#include "connection/connection_manager.hpp"

#include <thread>

namespace spacemouse_driver {

ConnectionManager::ConnectionManager(
  std::shared_ptr<DriverContext> context,
  std::shared_ptr<ConnectionMethod> conn_method)
: _context(context),
  _conn_method(conn_method),
  _state(ConnectionState::Disconnected),
  _running(false) {
  _context->logger->debug("ConnectionManager initialized");
}

ConnectionManager::~ConnectionManager() {
  stop();
}

void ConnectionManager::try_connect() {
  std::lock_guard<std::mutex> transition(_transition_mutex);
  if (_state == ConnectionState::Connected) { return; }

  auto device = _conn_method->connect(_context);
  if (!device) { return; }

  _context->logger->log("Connected to SpaceMouse device: " + device->get_name());
  change_state(ConnectionState::Connected, device);
}

void ConnectionManager::start() {
  if (_running) {
    _context->logger->warning("ConnectionManager is already running");
    return;
  }
  _running = true;
  _connect_thread = std::thread(&ConnectionManager::connect_loop, this);
  _context->logger->debug("ConnectionManager started");
}

void ConnectionManager::stop() {
  {
    std::lock_guard<std::mutex> lock(_wait_mutex);
    _running = false;
  }
  _wait_cv.notify_all();
  if (_connect_thread.joinable()) {
    _connect_thread.join();
    _context->logger->debug("ConnectionManager stopped");
  }
  disconnect();
}

void ConnectionManager::connect_loop() {
  while (_running) {
    if (_state == ConnectionState::Disconnected) {
      try_connect();
    }
    std::unique_lock<std::mutex> lock(_wait_mutex);
    _wait_cv.wait_for(lock, _connect_retry_interval.load(), [this] { return !_running; });
  }
}

void ConnectionManager::disconnect() {
  std::lock_guard<std::mutex> transition(_transition_mutex);
  if (_state != ConnectionState::Connected) { return; }

  auto device = get_device();
  _context->logger->log("Disconnecting from SpaceMouse device: " + device->get_name());
  change_state(ConnectionState::Disconnected, nullptr);
  _context->hid_backend->close(device);
}

ConnectionState ConnectionManager::get_state() const {
  return _state;
}

std::optional<Model> ConnectionManager::get_connected_model() const {
  std::lock_guard<std::mutex> lock(_mutex);
  if (_device) {
    return _device->config.model;
  }
  return std::nullopt;
}

std::shared_ptr<DeviceHandle> ConnectionManager::get_device() const {
  std::lock_guard<std::mutex> lock(_mutex);
  return _device;
}

void ConnectionManager::set_state_change_callback(
  std::function<void(ConnectionState, std::shared_ptr<DeviceHandle>)> callback) {
  std::lock_guard<std::mutex> lock(_mutex);
  _state_change_callback = callback;
}

void ConnectionManager::set_connect_retry_interval(std::chrono::milliseconds interval) {
  _connect_retry_interval = interval;
}

void ConnectionManager::change_state(ConnectionState new_state, std::shared_ptr<DeviceHandle> device) {
  std::function<void(ConnectionState, std::shared_ptr<DeviceHandle>)> callback;
  {
    std::lock_guard<std::mutex> lock(_mutex);
    _device = device;
    _state = new_state;
    callback = _state_change_callback;
  }
  if (callback) {
    callback(new_state, device);
  }
}

}  // namespace spacemouse_driver
