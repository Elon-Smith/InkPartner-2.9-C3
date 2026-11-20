# Weather station e-paper firmware (ESP-IDF 5.5, ESP32-C3).
cmake_minimum_required(VERSION 3.16)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(weather_epaper)
include(tools/idf_tls_poll_fix.cmake)
