# Builds and runs the host tests (tests/host) with a native g++ (C++20).
#   ./tools/host_tests.ps1 [-Cxx path\to\g++.exe]
# They compile the real panel, layout, config, weather and portal sources;
# only the SPI bus and the clock are simulated.
param([string]$Cxx = $env:WEATHER_HOST_CXX)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
if (-not $Cxx) { $Cxx = (Get-Command g++ -ErrorAction SilentlyContinue).Source }
if (-not $Cxx) { throw 'g++ not found: pass -Cxx or set WEATHER_HOST_CXX' }
$cc = Join-Path (Split-Path $Cxx) 'gcc.exe'
if (-not (Test-Path $cc)) { $cc = 'gcc' }
$idf = if ($env:IDF_PATH) { $env:IDF_PATH } else { 'C:\esp\v5.5.5\esp-idf' }
$cjson = Join-Path $idf 'components/json/cJSON'
$out = Join-Path $root 'build/host-tests'
New-Item -ItemType Directory -Force $out | Out-Null

$sources = @(
  'tests/host/main.cpp', 'tests/host/test_epd.cpp', 'tests/host/test_layout.cpp', 'tests/host/test_logic.cpp',
  'tests/host/test_offline.cpp', 'tests/host/test_button.cpp', 'main/net/offline_policy.cpp', 'main/net/clock_drift.cpp', 'main/ui/power_screens.cpp',
  'components/epd/src/canvas.cpp', 'components/epd/src/detect.cpp', 'components/epd/src/panel_2in9d.cpp', 'components/epd/src/panel_wx29.cpp',
  'main/config/app_config.cpp', 'main/config/validate.cpp', 'main/net/http_date.cpp',
  'main/portal/portal_state.cpp', 'main/portal/dns_packet.cpp', 'main/ui/bitmaps.cpp', 'main/ui/layout.cpp',
  'main/weather/backoff.cpp', 'main/weather/weather_parse.cpp', 'main/weather/weather_util.cpp'
  'tests/host/test_news.cpp', 'main/news/news.cpp', 'main/news/rss.cpp', 'main/board/retained.cpp',
  'tests/host/test_factory.cpp', 'main/factory/shipping.cpp',
  'tests/host/test_pages.cpp', 'main/ui/pages.cpp', 'main/calendar/cn_calendar.cpp', 'main/stock/stock_parse.cpp',
  'tests/host/test_custom.cpp', 'main/kit/kit.cpp', 'main/kit/rotation.cpp', 'main/kit/registry.cpp',
  'tests/host/test_features.cpp', 'main/config/features.cpp', 'main/ui/feature_pages.cpp', 'main/ui/poems.cpp',
  'main/weather/snapshot.cpp', 'tests/host/test_frame_cache.cpp', 'main/ui/frame_cache.cpp',
  'tests/host/test_health.cpp', 'main/board/health.cpp'
) | ForEach-Object { Join-Path $root $_ }
# The page templates of the WorkBuddy Skill are tested when that directory is
# present; it is not part of every checkout.
$templates = Join-Path $root 'skill/inkpartner-29/templates'
$templateArgs = @()
if (Test-Path $templates) {
  $sources += Get-ChildItem $templates -Filter *.cpp | ForEach-Object FullName
  $templateArgs = @('-DIP29_SKILL_TEMPLATES', '-I', $templates)
}

& $cc -c -O1 "$cjson/cJSON.c" -o "$out/cJSON.o"
if ($LASTEXITCODE) { throw 'cJSON compile failed' }
$qr = Join-Path $root 'managed_components/espressif__qrcode'
if (-not (Test-Path "$qr/qrcodegen.c")) { throw 'QR dependency missing: run ./tools/build.ps1 first' }
& $cc -c -O1 "$qr/qrcodegen.c" -o "$out/qrcodegen.o"
if ($LASTEXITCODE) { throw 'QR compile failed' }
& $Cxx -std=gnu++20 -O1 -Wall -Wextra -Werror -Wno-missing-field-initializers -finput-charset=UTF-8 `
  -I "$root/components/epd/include" -I "$root/main" -I "$root/tests/host" -I $cjson -I $qr `
  @templateArgs `
  @sources "$out/cJSON.o" "$out/qrcodegen.o" -o "$out/host_tests.exe"
if ($LASTEXITCODE) { throw 'host test compile failed' }
& "$out/host_tests.exe" $root
if ($LASTEXITCODE) { throw 'host tests failed' }

# Exercise the actual station connection code with deterministic IDF events.
& $Cxx -std=gnu++20 -O1 -Wall -Wextra -Werror `
  -I "$root/tests/host/wifi_fake" -I "$root/main" -I "$root/tests/host" `
  "$root/tests/host/main.cpp" "$root/tests/host/test_station_attempt.cpp" "$root/main/net/station_attempt.cpp" `
  -o "$out/station_tests.exe"
if ($LASTEXITCODE) { throw 'station event test compile failed' }
& "$out/station_tests.exe" $root
if ($LASTEXITCODE) { throw 'station event tests failed' }

& $Cxx -std=gnu++20 -O1 -Wall -Wextra -Werror `
  -I "$root/tests/host/power_fake" -I "$root/main" -I "$root/tests/host" `
  "$root/tests/host/main.cpp" "$root/tests/host/test_power.cpp" "$root/main/board/power.cpp" "$root/main/board/health.cpp" `
  -o "$out/power_tests.exe"
if ($LASTEXITCODE) { throw 'power test compile failed' }
& "$out/power_tests.exe" $root
if ($LASTEXITCODE) { throw 'power tests failed' }

# Execute app_main itself across simulated boots; hardware, network and UI are
# injected at their public boundaries, while the real scheduling code runs.
& $Cxx -std=gnu++20 -O1 -Wall -Wextra -Werror `
  -I "$root/tests/host/app_fake" -I "$root/tests/host/power_fake" -I "$root/main" -I "$root/tests/host" `
  "$root/tests/host/main.cpp" "$root/tests/host/test_app_flow.cpp" "$root/tests/host/test_app_hours.cpp" "$root/main/app_main.cpp" `
  "$root/main/factory/shipping.cpp" "$root/main/net/offline_policy.cpp" "$root/main/net/clock_drift.cpp" "$root/main/weather/backoff.cpp" "$root/main/news/news.cpp" "$root/main/news/rss.cpp" `
  "$root/main/stock/stock_parse.cpp" "$root/main/calendar/cn_calendar.cpp" "$root/main/weather/weather_util.cpp" `
  "$root/main/kit/rotation.cpp" "$root/tests/host/custom_fake.cpp" "$root/main/weather/snapshot.cpp" "$root/main/board/health.cpp" -o "$out/app_tests.exe"
if ($LASTEXITCODE) { throw 'app flow test compile failed' }
& "$out/app_tests.exe" $root
if ($LASTEXITCODE) { throw 'app flow tests failed' }

# app_main again, with a fetch and full refresh that take time: a refresh that
# ends after a minute boundary must not leave the previous minute displayed.
& $Cxx -std=gnu++20 -O1 -Wall -Wextra -Werror `
  -I "$root/tests/host/app_fake" -I "$root/tests/host/power_fake" -I "$root/main" -I "$root/tests/host" `
  "$root/tests/host/main.cpp" "$root/tests/host/test_clock_timing.cpp" "$root/main/app_main.cpp" `
  "$root/main/factory/shipping.cpp" "$root/main/net/offline_policy.cpp" "$root/main/net/clock_drift.cpp" "$root/main/weather/backoff.cpp" "$root/main/news/news.cpp" "$root/main/news/rss.cpp" `
  "$root/main/stock/stock_parse.cpp" "$root/main/calendar/cn_calendar.cpp" "$root/main/weather/weather_util.cpp" `
  "$root/main/kit/rotation.cpp" "$root/tests/host/custom_fake.cpp" "$root/main/weather/snapshot.cpp" "$root/main/board/health.cpp" -o "$out/clock_tests.exe"
if ($LASTEXITCODE) { throw 'clock timing test compile failed' }
& "$out/clock_tests.exe" $root
if ($LASTEXITCODE) { throw 'clock timing tests failed' }

# Real HTTPS/DNS and SNTP, with late DNS callbacks and streaming peers.
& $Cxx -std=gnu++20 -O1 -Wall -Wextra -Werror -Wno-missing-field-initializers -finput-charset=UTF-8 -I "$root/tests/host/network_fake" -I "$root/tests/host/power_fake" -I "$root/main" -I "$root/tests/host" "$root/tests/host/main.cpp" "$root/tests/host/test_network_cancel.cpp" "$root/main/net/https.cpp" "$root/main/net/time_sync.cpp" -o "$out/network_tests.exe"
if ($LASTEXITCODE) { throw 'network cancellation test compile failed' }
& "$out/network_tests.exe" $root
if ($LASTEXITCODE) { throw 'network cancellation tests failed' }

# Real portal run loop and HTTP handlers: cancellation and commit precedence.
& $Cxx -std=gnu++20 -O1 -Wall -Wextra -Werror -Wno-missing-field-initializers -finput-charset=UTF-8 -I "$root/tests/host/network_fake" -I "$root/tests/host/power_fake" -I "$root/main" -I "$root/tests/host" -I $cjson "$root/tests/host/main.cpp" "$root/tests/host/test_portal_cancel.cpp" "$root/main/portal/portal.cpp" "$root/main/net/clock_drift.cpp" `
  "$root/main/config/features.cpp" "$root/main/weather/weather_util.cpp" `
  "$root/main/calendar/cn_calendar.cpp" "$root/main/ui/feature_pages.cpp" "$root/main/ui/poems.cpp" "$root/main/kit/kit.cpp" `
  "$root/components/epd/src/canvas.cpp" "$root/main/ui/layout.cpp" "$root/main/ui/bitmaps.cpp" -I "$root/components/epd/include" -I $qr "$out/qrcodegen.o" `
  "$out/cJSON.o" -o "$out/portal_tests.exe"
if ($LASTEXITCODE) { throw 'portal cancellation test compile failed' }
& "$out/portal_tests.exe" $root
if ($LASTEXITCODE) { throw 'portal cancellation tests failed' }

# Real portal handlers, draft rules and config save in the order index.html
# calls them (no secrets in responses, time sync, finish/expiry, legacy paths).
& $Cxx -std=gnu++20 -O1 -Wall -Wextra -Werror -Wno-missing-field-initializers -finput-charset=UTF-8 -I "$root/tests/host/network_fake" -I "$root/tests/host/power_fake" -I "$root/main" -I "$root/tests/host" -I $cjson "$root/tests/host/main.cpp" "$root/tests/host/test_portal_contract.cpp" "$root/main/portal/portal.cpp" "$root/main/net/clock_drift.cpp" "$root/main/portal/portal_state.cpp" "$root/main/config/app_config.cpp" "$root/main/config/validate.cpp" "$root/main/weather/weather_parse.cpp" "$root/main/weather/weather_util.cpp" "$root/main/stock/stock_parse.cpp" "$root/main/calendar/cn_calendar.cpp" `
  "$root/main/config/features.cpp" "$root/main/ui/feature_pages.cpp" "$root/main/ui/poems.cpp" "$root/main/kit/kit.cpp" "$root/components/epd/src/canvas.cpp" "$root/main/ui/layout.cpp" "$root/main/ui/bitmaps.cpp" `
  -I "$root/components/epd/include" -I $qr "$out/qrcodegen.o" "$out/cJSON.o" -o "$out/contract_tests.exe"
if ($LASTEXITCODE) { throw 'portal contract test compile failed' }
& "$out/contract_tests.exe" $root
if ($LASTEXITCODE) { throw 'portal contract tests failed' }

# Real weather.cpp: classification of weather service responses.
& $Cxx -std=gnu++20 -O1 -Wall -Wextra -Werror -finput-charset=UTF-8 -I "$root/tests/host/power_fake" -I "$root/main" -I "$root/tests/host" -I $cjson "$root/tests/host/main.cpp" "$root/tests/host/test_weather_fetch.cpp" "$root/main/weather/weather.cpp" "$root/main/weather/weather_parse.cpp" "$root/main/weather/weather_util.cpp" "$root/main/config/validate.cpp" "$root/main/net/http_date.cpp" "$out/cJSON.o" -o "$out/weather_tests.exe"
if ($LASTEXITCODE) { throw 'weather fetch test compile failed' }
& "$out/weather_tests.exe" $root
if ($LASTEXITCODE) { throw 'weather fetch tests failed' }

# Actual sampling adapter with deterministic timer ticks and GPIO transitions.
& $Cxx -std=gnu++20 -O1 -Wall -Wextra -Werror -I "$root/tests/host/button_fake" -I "$root/tests/host/power_fake" -I "$root/main" -I "$root/tests/host" "$root/tests/host/main.cpp" "$root/tests/host/test_button_runtime.cpp" "$root/main/board/button.cpp" -o "$out/button_tests.exe"
if ($LASTEXITCODE) { throw 'button runtime test compile failed' }
& "$out/button_tests.exe" $root
if ($LASTEXITCODE) { throw 'button runtime tests failed' }

# Offline probe for the live RSS snapshot and two-layout visual acceptance.
& $Cxx -std=gnu++20 -O1 -Wall -Wextra -Werror -finput-charset=UTF-8 `
  -I "$root/components/epd/include" -I "$root/main" -I $cjson -I $qr `
  "$root/tests/host/news_probe.cpp" "$root/main/news/rss.cpp" "$root/components/epd/src/canvas.cpp" `
  "$root/main/ui/layout.cpp" "$root/main/ui/bitmaps.cpp" "$root/main/weather/weather_parse.cpp" `
  "$root/main/weather/weather_util.cpp" "$root/main/config/validate.cpp" "$out/cJSON.o" "$out/qrcodegen.o" `
  -o "$out/news_probe.exe"
if ($LASTEXITCODE) { throw 'news probe compile failed' }
