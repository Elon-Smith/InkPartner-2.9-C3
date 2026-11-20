idf_component_register(
  SRCS "src/canvas.cpp" "src/detect.cpp" "src/panel_wx29.cpp" "src/panel_2in9d.cpp" "src/spi_bus.cpp"
  INCLUDE_DIRS "include"
  REQUIRES esp_driver_spi esp_driver_gpio esp_timer
)
