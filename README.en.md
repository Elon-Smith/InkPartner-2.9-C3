[简体中文](README.md) | **English**

# InkPartner 2.9 · ESP32-C3 E-Paper Weather Clock

A low-power weather clock built on the ESP32-C3 and a 2.9-inch e-paper panel, written as a native **ESP-IDF 5.5** project. It shows current weather, a two-day forecast, air quality, the Chinese lunar date, a minute clock and a news headline. Weather comes from China Weather (weather.com.cn) and **needs no API key**. Between refreshes the chip stays in deep sleep.

<p align="center"><img src="docs/images/inkpartner-29.webp" alt="InkPartner 2.9 photo" width="560"></p>

## Features

- **Weather**: current conditions, temperature, humidity and air quality, plus today's and tomorrow's forecast.
- **Clock and calendar**: Gregorian and lunar dates, with a partial clock refresh every minute (can be turned off).
- **Headline**: one China News headline, fetched during each weather update; a weather summary is shown if it fails.
- **Phone setup**: join the device hotspot and a setup page opens. It scans Wi-Fi, locates your city and checks the weather before saving.
- **Low power**: deep sleep between refreshes; the MCU light-sleeps while the panel is busy.
- **Two panels**: EPD_2IN9D and HINK-E029A01, detected automatically during first setup.

## Hardware

| Item | Details |
|---|---|
| MCU | ESP32-C3, 4 MB flash, CH343 USB-UART, USB powered |
| Panel | 2.9-inch 128×296: **EPD_2IN9D** (`epd2in9d`, verified) or **HINK-E029A01** (`wx29`, full refresh verified) |
| Buttons | Right IO0 (setup / refresh), left EN (restart) |

Pinout and panel differences: [docs/HARDWARE.md](docs/HARDWARE.md). Pins can be changed in menuconfig under "Weather station → Board pins".

## Getting started

### 1. Requirements (Windows)

- [ESP-IDF 5.5](https://docs.espressif.com/projects/esp-idf/en/v5.5/esp32c3/get-started/) (PowerShell environment)
- PowerShell 7
- Optional: Python 3 with tkinter and pyserial for the one-click flasher; a host gcc / g++ to build the flash package and run host tests

### 2. Build

```powershell
./tools/build.ps1
```

### 3. Flash

**New device (including fonts and icons)**: build the flash package once, then double-click `一键烧录.cmd` in the repository root, pick the serial port and start flashing.

```powershell
./tools/prepare_quick_flash.ps1
```

> One-click flashing **erases the whole 4 MB flash**, removing saved Wi-Fi and settings. Two modes: **ship** (default) shows the brand page and sleeps until the right-hand IO0 key is pressed, then opens setup; **test** goes straight into setup. See [docs/BUILD.md](docs/BUILD.md).

**Updating an existing device (keeps settings)**: writes only the bootloader, partition table and application.

```powershell
./tools/flash.ps1 -Port COM3 -Monitor
```

More details (in Chinese): [docs/BUILD.md](docs/BUILD.md).

## Usage

1. On a device with no settings yet, the screen shows a setup QR code.
2. Join the **EPD29-XXXX** hotspot on your phone; the setup page opens automatically. If it doesn't, browse to `http://192.168.4.1/`.
3. Choose a 2.4 GHz Wi-Fi network, confirm the weather location and press **完成设置** (Finish) to save. The panel model is preselected; you can change it under "更多设置" (More settings).

| Action | Result |
|---|---|
| Short press IO0 | Refresh weather now |
| Hold IO0 for about 3 s | Open setup (10 minutes) |
| Short press IO0 during setup | Leave setup without saving |
| Press EN | Restart; settings are kept |

The setup flow is described in [docs/PORTAL.md](docs/PORTAL.md).

## Development and tests

```powershell
./tools/host_tests.ps1 -Cxx C:\path\to\g++.exe
```

Host tests compile the real panel protocols, layouts, configuration, weather parsing and setup code on a PC. They compare the output byte for byte with golden data recorded from the original firmware. They do not replace testing on real hardware.

## Repository layout

```text
main/            Application: wake flow, Wi-Fi, weather, headline, setup page, layouts
components/epd/  Panel drivers: EPD_2IN9D, HINK-E029A01, model detection, framebuffer
components/uzlib gzip decoder (third party)
assets/fs/       LittleFS resources: fonts and weather icons
assets/factory/  Shipping screen and resource checksums
tests/           Host tests and golden data
tools/           Build, flash, one-click flasher and host-test scripts
docs/            Build, hardware, setup and project notes (Chinese)
```

Architecture and runtime details: [docs/PROJECT.md](docs/PROJECT.md).

## Credits and license

This project derives from duck531a98's [ESP8266 e-paper weather station](https://github.com/duck531a98/esp8266-weather-station-epaper) ([4.2-inch hardware on OSHWHub](https://oshwhub.com/duck/4-2-cun-mo-shui-ping-ri-li)). Thanks to duck531a98, and to Mike, Daniel and Fred for the original ESP8266 weather-station, JSON and e-paper work.

- EPD_2IN9D panel sequences are adapted from Waveshare (MIT license).
- gzip decoding uses uzlib (Zlib license).
- This project is released under [GPL-3.0](LICENSE).

Never commit Wi-Fi passwords, device configuration files or built firmware.
