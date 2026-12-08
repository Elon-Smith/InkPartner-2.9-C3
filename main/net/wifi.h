#pragma once
// Wi-Fi station and configuration access point. Credentials are never stored
// by the Wi-Fi driver (RAM storage); they come from /config.json.
#include <cstdint>
#include <string>
#include <vector>
#include "net/connection_result.h"
#include "net/cancel.h"

// Last successful access point, kept in RTC memory and NVS ("weather-net"/"ap")
// so the next connection can skip the scan. Layout matches the old firmware.
struct WifiHint {
  uint32_t magic;
  uint32_t ssidHash;
  uint8_t channel;
  uint8_t bssid[6];
  uint8_t reserved;
  uint32_t checksum;
};
static_assert(sizeof(WifiHint) == 20, "NVS layout");

namespace wifi {

bool hintValid(const WifiHint& hint, const std::string& ssid);

// Directed connect from `hint` (2.5 s), then a normal scan; 10 s in total.
// Updates `hint` on success and clears it after a directed miss.
ConnectResult connect(const std::string& ssid, const std::string& password, WifiHint& hint,
                      operation::Cancel cancel = {});
struct Network { std::string ssid; int rssi; bool secure; };
enum class Failure { None, Authentication, NotFound, Timeout, Internal };
Failure lastFailure();
operation::Result scan(std::vector<Network>& out, operation::Cancel cancel = {});
std::string hotspotName();
bool stationReady();
// Open EPD29-XXXX AP, preserved during station scans/connects.
bool startAccessPoint();
// True once a phone has associated with the AP since startAccessPoint().
bool accessPointJoined();
// Name of the connected station network, or "" when not connected.
std::string connectedSsid();
// True between a successful start (station or portal AP) and stop().
bool running();
void stop();

}  // namespace wifi
