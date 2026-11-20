#include "weather/weather_parse.h"
#include <fstream>
#include <iostream>
int main(int argc, char** argv) {
  if (argc != 3) return 2;
  std::ifstream f(argv[2], std::ios::binary);
  const std::string body((std::istreambuf_iterator<char>(f)), {});
  WeatherData w;
  if (!weather::parseWeather(body, argv[1], w)) { std::cerr << "parser rejected response\n"; return 1; }
  std::cout << w.date << " " << w.city << " " << w.nowTemp << "C RH=" << w.nowHumidity
            << " AQI=" << w.aqi << " today=" << w.today.tempMin << "/" << w.today.tempMax
            << " tomorrow=" << w.tomorrow.tempMin << "/" << w.tomorrow.tempMax << "\n";
}
