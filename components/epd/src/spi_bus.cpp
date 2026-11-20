#include "epd/spi_bus.h"

#include <algorithm>
#include <cstring>

#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

namespace epd {
namespace {

constexpr spi_host_device_t kHost = SPI2_HOST;
constexpr size_t kChunk = 1024;
const char* const TAG = "epd_bus";

// DMA needs internal RAM; LUTs and fonts may live in flash, so stage them.
DMA_ATTR uint8_t staging[kChunk];

void outputLevel(gpio_num_t pin, int level) {
  gpio_set_level(pin, level);
  gpio_set_direction(pin, GPIO_MODE_OUTPUT);
}

}  // namespace

esp_err_t SpiBus::begin(int clockHz) {
  if (device_) return ESP_OK;
  outputLevel(pins_.cs, 1);
  outputLevel(pins_.dc, 1);
  gpio_set_direction(pins_.rst, GPIO_MODE_OUTPUT);
  gpio_set_direction(pins_.busy, GPIO_MODE_INPUT);
  gpio_set_pull_mode(pins_.busy, GPIO_FLOATING);

  spi_bus_config_t bus = {};
  bus.mosi_io_num = pins_.mosi;
  bus.miso_io_num = -1;
  bus.sclk_io_num = pins_.sclk;
  bus.quadwp_io_num = -1;
  bus.quadhd_io_num = -1;
  bus.max_transfer_sz = kChunk;
  ESP_RETURN_ON_ERROR(spi_bus_initialize(kHost, &bus, SPI_DMA_CH_AUTO), TAG, "bus init");

  spi_device_interface_config_t dev = {};
  dev.clock_speed_hz = clockHz;
  dev.mode = 0;
  dev.spics_io_num = -1;  // CS stays low across chunked transfers
  dev.queue_size = 1;
  dev.flags = SPI_DEVICE_HALFDUPLEX;
  esp_err_t err = spi_bus_add_device(kHost, &dev, &device_);
  if (err != ESP_OK) {
    spi_bus_free(kHost);
    device_ = nullptr;
  }
  return err;
}

void SpiBus::end() {
  if (device_) {
    spi_bus_remove_device(device_);
    spi_bus_free(kHost);
    device_ = nullptr;
  }
  outputLevel(pins_.cs, 1);
  outputLevel(pins_.dc, 1);
  outputLevel(pins_.sclk, 0);
  outputLevel(pins_.mosi, 0);
}

void SpiBus::write(const uint8_t* bytes, size_t count) {
  if (!device_) return;
  while (count) {
    const size_t n = std::min(count, kChunk);
    memcpy(staging, bytes, n);
    spi_transaction_t t = {};
    t.length = n * 8;
    t.tx_buffer = staging;
    spi_device_polling_transmit(device_, &t);
    bytes += n;
    count -= n;
  }
}

void SpiBus::command(uint8_t cmd) {
  gpio_set_level(pins_.cs, 0);
  gpio_set_level(pins_.dc, 0);
  write(&cmd, 1);
  gpio_set_level(pins_.cs, 1);
}

void SpiBus::data(const uint8_t* bytes, size_t count) {
  gpio_set_level(pins_.cs, 0);
  gpio_set_level(pins_.dc, 1);
  write(bytes, count);
  gpio_set_level(pins_.cs, 1);
}

void SpiBus::repeat(uint8_t value, size_t count) {
  if (!device_) return;
  gpio_set_level(pins_.cs, 0);
  gpio_set_level(pins_.dc, 1);
  memset(staging, value, kChunk);
  while (count) {
    const size_t n = std::min(count, kChunk);
    spi_transaction_t t = {};
    t.length = n * 8;
    t.tx_buffer = staging;
    spi_device_polling_transmit(device_, &t);
    count -= n;
  }
  gpio_set_level(pins_.cs, 1);
}

void SpiBus::setReset(bool high) { gpio_set_level(pins_.rst, high ? 1 : 0); }

bool SpiBus::busyHigh() { return gpio_get_level(pins_.busy) != 0; }

void SpiBus::delayMs(uint32_t ms) {
  // Short delays (the 2 ms reset pulse) keep the scheduler delay. Long ones
  // sleep on a timer only; the RC-clocked sleep timer may end marginally
  // early, so top up to the full duration on the high-resolution clock.
  if (idle_ && ms >= kIdleMinMs) {
    const int64_t end = esp_timer_get_time() + static_cast<int64_t>(ms) * 1000;
    if (idle_(ms, -1, false)) {
      const int64_t left = end - esp_timer_get_time();
      if (left > 0) esp_rom_delay_us(static_cast<uint32_t>(left));
      return;
    }
  }
  vTaskDelay(pdMS_TO_TICKS(ms ? ms : 1));
}

void SpiBus::waitBusy(bool level, uint32_t maxMs) {
  if (idle_ && maxMs && idle_(maxMs, pins_.busy, level)) return;
  vTaskDelay(pdMS_TO_TICKS(2));  // original poll interval
}

uint32_t SpiBus::millis() { return static_cast<uint32_t>(esp_timer_get_time() / 1000); }

}  // namespace epd
