# Custom pages (main/custom/**) are the only sources the WorkBuddy Skill edits.
set(ip29_custom_sources)
set(ip29_custom_files)
if(NOT CMAKE_BUILD_EARLY_EXPANSION)
  file(GLOB_RECURSE ip29_custom_sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_LIST_DIR}/custom/*.cpp")
  file(GLOB_RECURSE ip29_custom_files CONFIGURE_DEPENDS "${CMAKE_CURRENT_LIST_DIR}/custom/*")
endif()

idf_component_register(
  SRCS
    "app_main.cpp"
    "board/power.cpp"
    "board/backstop.cpp"
    "board/health.cpp"
    "board/faultlog.cpp"
    "board/trace.cpp"
    "board/battery.cpp"
    "board/button.cpp"
    "board/retained.cpp"
    "calendar/cn_calendar.cpp"
    "factory/shipping.cpp"
    "config/app_config.cpp"
    "config/features.cpp"
    "config/validate.cpp"
    "net/http_date.cpp"
    "net/https.cpp"
    "net/time_sync.cpp"
    "net/wifi.cpp"
    "net/station_attempt.cpp"
    "net/clock_drift.cpp"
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
    "ui/feature_pages.cpp"
    "ui/frame_cache.cpp"
    "ui/poems.cpp"
    "ui/power_screens.cpp"
    "weather/backoff.cpp"
    "weather/weather.cpp"
    "weather/weather_parse.cpp"
    "weather/weather_util.cpp"
    "weather/snapshot.cpp"
    "kit/kit.cpp"
    "kit/registry.cpp"
    "kit/rotation.cpp"
    ${ip29_custom_sources}
  INCLUDE_DIRS "."
  EMBED_TXTFILES "portal/index.html"
  REQUIRES epd json mbedtls qrcode esp_wifi esp_netif esp_event esp_http_client esp_http_server
           nvs_flash esp_timer esp_driver_gpio esp_driver_uart esp_pm esp_adc esp_app_format
)

idf_component_get_property(qr_dir espressif__qrcode COMPONENT_DIR)
target_include_directories(${COMPONENT_LIB} PRIVATE "${qr_dir}")

# IP29_CUSTOM_HASH for the device identity line, regenerated whenever a file
# under main/custom changes (files added or removed re-run the globs above).
set(ip29_hash_header "${CMAKE_CURRENT_BINARY_DIR}/ip29_custom_hash.h")
add_custom_command(OUTPUT "${ip29_hash_header}"
  COMMAND ${CMAKE_COMMAND} -DROOT=${CMAKE_CURRENT_LIST_DIR}/custom -DOUT=${ip29_hash_header}
          -P ${CMAKE_CURRENT_LIST_DIR}/kit/custom_hash.cmake
  DEPENDS ${ip29_custom_files} "${CMAKE_CURRENT_LIST_DIR}/kit/custom_hash.cmake"
  VERBATIM)
add_custom_target(ip29_custom_hash DEPENDS "${ip29_hash_header}")
add_dependencies(${COMPONENT_LIB} ip29_custom_hash)
set_source_files_properties(kit/registry.cpp PROPERTIES OBJECT_DEPENDS "${ip29_hash_header}")
target_include_directories(${COMPONENT_LIB} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
