#pragma once
#include <cstdint>

namespace wifi {

enum class ConnectStatus : uint8_t { Connected, NetworkNotFound, AuthFailed, IpTimeout, Timeout, DriverError, Cancelled };
enum class ConnectStage : uint8_t { Init, FastConnect, Scan, Association, Dhcp };

struct ConnectResult {
  ConnectStatus status = ConnectStatus::DriverError;
  uint16_t reason = 0;
  ConnectStage stage = ConnectStage::Init;
  bool connected() const { return status == ConnectStatus::Connected; }
  explicit operator bool() const { return connected(); }
};

// A timeout/incomplete scan must never be classified as a missing network.
constexpr ConnectStatus scanOutcome(bool completed, uint16_t matches) {
  return !completed ? ConnectStatus::Timeout
                    : matches == 0 ? ConnectStatus::NetworkNotFound : ConnectStatus::Connected;
}

}  // namespace wifi
