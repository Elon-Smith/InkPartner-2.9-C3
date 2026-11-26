idf_component_register(
  SRCS
    "app_main.cpp"
    "board/power.cpp"
    "board/battery.cpp"
    "board/button.cpp"
    "board/retained.cpp"
    "calendar/cn_calendar.cpp"
    "factory/shipping.cpp"
    "config/app_config.cpp"
    "config/validate.cpp"
    "net/http_date.cpp"
    "net/https.cpp"
    "net/time_sync.cpp"
    "net/wifi.cpp"
    "net/station_attempt.cpp"
    "net/offline_policy.cpp"
    "news/news.cpp"
    "news/rss.cpp"
    "portal/portal.cpp"
    "portal/portal_state.cpp"
    "portal/dns_packet.cpp"
    "portal/captive_dns.cpp"
    "stock/stock_client.cpp"
    "stock/stock_parse.cpp"
    "ui/bitmaps.cpp"
    "ui/layout.cpp"
    "ui/pages.cpp"
    "ui/power_screens.cpp"
    "weather/backoff.cpp"
    "weather/weather.cpp"
    "weather/weather_parse.cpp"
    "weather/weather_util.cpp"
  INCLUDE_DIRS "."
  EMBED_TXTFILES "portal/index.html"
  REQUIRES epd json mbedtls qrcode esp_wifi esp_netif esp_event esp_http_client esp_http_server
           nvs_flash esp_timer esp_driver_gpio esp_driver_uart esp_pm esp_adc
)

idf_component_get_property(qr_dir espressif__qrcode COMPONENT_DIR)
target_include_directories(${COMPONENT_LIB} PRIVATE "${qr_dir}")
