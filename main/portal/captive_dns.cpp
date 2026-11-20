#include "captive_dns.hpp"

#include <cstring>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"

namespace portal {
namespace {
constexpr char kTag[] = "captive_dns";
constexpr unsigned char kAddress[4] = {192, 168, 4, 1};
}  // namespace

esp_err_t CaptiveDns::Start() {
    if (running_) return ESP_OK;
    socket_ = lwip_socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (socket_ < 0) return ESP_FAIL;
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(53);
    std::memcpy(&address.sin_addr.s_addr, kAddress, sizeof(kAddress));
    timeval timeout{0, 200000};
    lwip_setsockopt(socket_, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    if (lwip_bind(socket_, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0) {
        lwip_close(socket_);
        socket_ = -1;
        return ESP_FAIL;
    }
    running_ = true;
    finished_ = false;
    if (xTaskCreate(Task, "captive_dns", 3072, this, 4, nullptr) != pdPASS) {
        running_ = false;
        finished_ = true;
        lwip_close(socket_);
        socket_ = -1;
        return ESP_ERR_NO_MEM;
    }
    ESP_LOGI(kTag, "captive DNS answering with 192.168.4.1");
    return ESP_OK;
}

void CaptiveDns::Stop() {
    running_ = false;
    for (int wait = 0; wait < 20 && !finished_; ++wait) vTaskDelay(pdMS_TO_TICKS(50));
    if (socket_ >= 0) {
        lwip_close(socket_);
        socket_ = -1;
    }
}

void CaptiveDns::Task(void* argument) {
    auto* self = static_cast<CaptiveDns*>(argument);
    unsigned char query[256];
    unsigned char answer[272];
    while (self->running_) {
        sockaddr_in client{};
        socklen_t client_length = sizeof(client);
        const int received = lwip_recvfrom(self->socket_, query, sizeof(query), 0,
                                           reinterpret_cast<sockaddr*>(&client), &client_length);
        if (received <= 0) continue;
        const std::size_t length = BuildDnsAnswer(query, static_cast<std::size_t>(received), answer, sizeof(answer));
        if (length > 0) {
            lwip_sendto(self->socket_, answer, length, 0, reinterpret_cast<sockaddr*>(&client), client_length);
        }
    }
    self->finished_ = true;
    vTaskDelete(nullptr);
}
}  // namespace portal
