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

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "connection/hid_backend.hpp"
#include "device/device_registry.hpp"
#include "device/shared_device_manager.hpp"

namespace spacemouse_driver::test {

using Report = std::vector<uint8_t>;

struct FakeUsb {
  std::mutex mutex;
  std::condition_variable cv;
  bool plugged = true;
  bool open_fails = false;
  bool stalled = false;
  bool fail_next_read = false;
  bool second_device = false;
  bool first_open_fails = false;
  uint16_t pid = 0xc633;
  int interface = 1;
  int open_handles = 0;
  int opens = 0;
  std::deque<Report> reports;

  void send(Report report) {
    std::lock_guard<std::mutex> lock(mutex);
    reports.push_back(std::move(report));
    cv.notify_all();
  }

  void set_plugged(bool value) {
    std::lock_guard<std::mutex> lock(mutex);
    plugged = value;
    reports.clear();
    cv.notify_all();
  }

  // One failed read while the device can be opened again at once, returns after the driver reopened it
  bool glitch(std::chrono::milliseconds timeout) {
    std::unique_lock<std::mutex> lock(mutex);
    const int opens_before = opens;
    fail_next_read = true;
    reports.clear();
    cv.notify_all();
    return cv.wait_for(lock, timeout, [&] { return opens > opens_before; });
  }

  template<typename T>
  T get(T FakeUsb::* field) {
    std::lock_guard<std::mutex> lock(mutex);
    return this->*field;
  }

  template<typename T>
  void set(T FakeUsb::* field, T value) {
    std::lock_guard<std::mutex> lock(mutex);
    this->*field = value;
  }
};

class FakeHidBackend : public HidBackend {
public:
  explicit FakeHidBackend(std::shared_ptr<FakeUsb> usb)
  : HidBackend(std::make_shared<SharedDeviceManager>()), _usb(std::move(usb)) { }

  std::vector<DeviceInfo> enumerate() override {
    std::lock_guard<std::mutex> lock(_usb->mutex);
    if (!_usb->plugged) { return { }; }
    std::vector<DeviceInfo> devices = { { "/dev/fake", 0x256f, _usb->pid, _usb->interface } };
    if (_usb->second_device) { devices.push_back({ "/dev/fake2", 0x256f, _usb->pid, _usb->interface }); }
    return devices;
  }

  std::shared_ptr<DeviceHandle> open(const std::string& path, uint16_t vid, uint16_t pid) override {
    std::lock_guard<std::mutex> lock(_usb->mutex);
    if (!_usb->plugged || _usb->open_fails) { return nullptr; }
    if (_usb->first_open_fails && path == "/dev/fake") { return nullptr; }
    ++_usb->open_handles;
    ++_usb->opens;
    _usb->cv.notify_all();
    return std::make_shared<DeviceHandle>(nullptr, *DeviceRegistry::get(vid, pid), path);
  }

  int read(std::shared_ptr<DeviceHandle>&, uint8_t* buf, size_t len) override {
    std::unique_lock<std::mutex> lock(_usb->mutex);
    _usb->cv.wait_for(lock, std::chrono::milliseconds(20), [this] {
        return !_usb->plugged || _usb->fail_next_read || !_usb->reports.empty();
      });
    while (_usb->stalled) {
      _usb->cv.wait_for(lock, std::chrono::milliseconds(5));
    }
    if (!_usb->plugged || std::exchange(_usb->fail_next_read, false)) { return -1; }
    if (_usb->reports.empty()) { return 0; }
    const Report report = std::move(_usb->reports.front());
    _usb->reports.pop_front();
    const size_t size = std::min(len, report.size());
    std::copy_n(report.begin(), size, buf);
    return static_cast<int>(size);
  }

  void close(std::shared_ptr<DeviceHandle>& handle) noexcept override {
    std::lock_guard<std::mutex> lock(_usb->mutex);
    --_usb->open_handles;
    handle.reset();
  }

private:
  std::shared_ptr<FakeUsb> _usb;
};

}  // namespace spacemouse_driver::test
