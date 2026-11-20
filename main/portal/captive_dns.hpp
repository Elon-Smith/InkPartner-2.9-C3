#pragma once

#include <atomic>

#include "esp_err.h"
#include "portal/dns_packet.h"

namespace portal {
// Answers every DNS A query from setup-hotspot clients with 192.168.4.1 so the
// phone's captive-portal check opens the setup page automatically.
class CaptiveDns final {
  public:
    esp_err_t Start();
    void Stop();
    ~CaptiveDns() { Stop(); }
  private:
    static void Task(void* argument);
    int socket_ = -1;
    std::atomic<bool> running_{false};
    std::atomic<bool> finished_{true};
};
}  // namespace portal
