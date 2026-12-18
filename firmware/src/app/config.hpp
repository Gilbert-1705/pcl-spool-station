// The station's settings, kept in NVS.
#pragma once

#include <cstdint>
#include <string>

#include "core/i18n.hpp"
#include "core/scale_filter.hpp"
#include "core/tls.hpp"

namespace pss {

struct Config {
  std::string wifiSsid;
  std::string wifiPass;
  std::string server;  // http(s)://host[:port] of Prusa Connect Local
  std::string token;   // PCL API token, scope operate
  TlsTrust tls;        // how an https:// server is trusted
  std::string stationKey;  // 64 hex digits, made on the station, never shown
  bool paired = false;     // the server took stationKey at least once
  std::string module = "com.github.aux.gilbert-1705.pcl-spool-station";
  std::string lang = "en";  // language code; files beyond en/de live in the asset cache
  std::string skin = "prusa_pro";
  bool prefsPending = false;  // chosen on the station while offline
  bool flipped = false;
  bool autoBook = false;  // book a still spool's weight by itself
  std::uint8_t brightness = 200;
  Calibration cal;

  [[nodiscard]] bool complete() const { return !wifiSsid.empty() && !server.empty() && !token.empty(); }
};

Config loadConfig();
void saveConfig(const Config& c);
void saveCalibration(const Calibration& cal);

}  // namespace pss
