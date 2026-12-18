#include "app/config.hpp"

#include <Preferences.h>

namespace pss {
namespace {
constexpr const char* kNamespace = "pss";

std::string get(Preferences& p, const char* key, const char* fallback = "") {
  return std::string(p.getString(key, fallback).c_str());
}
}  // namespace

Config loadConfig() {
  Config c;
  Preferences p;
  if (!p.begin(kNamespace, true)) return c;
  c.wifiSsid = get(p, "ssid");
  c.wifiPass = get(p, "pass");
  c.server = get(p, "server");
  c.token = get(p, "token");
  c.module = get(p, "module", c.module.c_str());
  c.tls.fingerprint = normalizeFingerprint(get(p, "tls_fp"));
  c.tls.ca = get(p, "tls_ca");
  if (!validCaPem(c.tls.ca)) c.tls.ca.clear();
  c.tls.insecure = p.getBool("tls_ins", false);
  c.stationKey = get(p, "st_key");
  c.paired = p.getBool("st_paired", false);
  // Up to 0.1.0 the language was a number: 0 English, 1 German.
  if (p.isKey("lang_code")) {
    c.lang = get(p, "lang_code", "en");
  } else {
    c.lang = p.getUChar("lang", 0) == 1 ? "de" : "en";
  }
  c.skin = get(p, "skin", c.skin.c_str());
  c.prefsPending = p.getBool("prefs_pend", false);
  c.flipped = p.getBool("flip", false);
  c.autoBook = p.getBool("autobook", false);
  c.brightness = p.getUChar("bright", 200);
  c.cal.offset = p.getInt("cal_off", 0);
  c.cal.countsPerGram = p.getFloat("cal_cpg", 420.0F);
  if (c.cal.countsPerGram == 0.0F) c.cal.countsPerGram = 420.0F;
  p.end();
  return c;
}

void saveConfig(const Config& c) {
  Preferences p;
  if (!p.begin(kNamespace, false)) return;
  p.putString("ssid", c.wifiSsid.c_str());
  p.putString("pass", c.wifiPass.c_str());
  p.putString("server", c.server.c_str());
  p.putString("token", c.token.c_str());
  p.putString("module", c.module.c_str());
  p.putString("tls_fp", c.tls.fingerprint.c_str());
  p.putString("tls_ca", c.tls.ca.c_str());
  p.putBool("tls_ins", c.tls.insecure);
  p.putString("st_key", c.stationKey.c_str());
  p.putBool("st_paired", c.paired);
  p.putString("lang_code", c.lang.c_str());
  p.putString("skin", c.skin.c_str());
  p.putBool("prefs_pend", c.prefsPending);
  p.putBool("flip", c.flipped);
  p.putBool("autobook", c.autoBook);
  p.putUChar("bright", c.brightness);
  p.end();
  saveCalibration(c.cal);
}

void saveCalibration(const Calibration& cal) {
  Preferences p;
  if (!p.begin(kNamespace, false)) return;
  p.putInt("cal_off", cal.offset);
  p.putFloat("cal_cpg", cal.countsPerGram);
  p.end();
}

}  // namespace pss
