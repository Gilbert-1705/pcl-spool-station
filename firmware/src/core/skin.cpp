#include "core/skin.hpp"

#include <ArduinoJson.h>

#include <cstring>

namespace pss {

const std::vector<Skin>& builtinSkins() {
  static const std::vector<Skin> skins = {
#define PSS_SKIN(id, name, a, at, oa, s, os, bg, bar, tx, mu, er, ok) {id, name, a, at, oa, s, os, bg, bar, tx, mu, er, ok},
#include "core/assets_gen.inc"
#undef PSS_SKIN
  };
  return skins;
}

const Skin& builtinSkin(const std::string& id) {
  for (const Skin& s : builtinSkins()) {
    if (s.id == id) return s;
  }
  return builtinSkins().front();
}

bool isBuiltinSkin(const std::string& id) {
  for (const Skin& s : builtinSkins()) {
    if (s.id == id) return true;
  }
  return false;
}

bool validSkinId(const std::string& id) {
  if (id.empty() || id.size() > 32) return false;
  for (const char c : id) {
    if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return false;
  }
  return true;
}

namespace {

bool hexColor(const char* s, std::uint32_t& out) {
  if (s == nullptr || std::strlen(s) != 7 || s[0] != '#') return false;
  std::uint32_t v = 0;
  for (int i = 1; i < 7; ++i) {
    const char c = s[i];
    v <<= 4;
    if (c >= '0' && c <= '9') v |= static_cast<std::uint32_t>(c - '0');
    else if (c >= 'a' && c <= 'f') v |= static_cast<std::uint32_t>(c - 'a' + 10);
    else if (c >= 'A' && c <= 'F') v |= static_cast<std::uint32_t>(c - 'A' + 10);
    else return false;
  }
  out = v;
  return true;
}

}  // namespace

bool parseSkin(const std::string& json, Skin& out, std::string* error) {
  auto setError = [error](const char* e) {
    if (error != nullptr) *error = e;
    return false;
  };

  JsonDocument doc;
  if (deserializeJson(doc, json) != DeserializationError::Ok) return setError("not JSON");
  if (std::strcmp(doc["format"] | "", "pss-skin/1") != 0) return setError("format is not pss-skin/1");
  const std::string id = doc["id"] | "";
  if (!validSkinId(id)) return setError("bad skin id");

  Skin s = builtinSkins().front();
  s.id = id;
  s.name = doc["name"] | id.c_str();
  if (s.name.size() > 40) s.name.resize(40);

  JsonObjectConst colors = doc["colors"].as<JsonObjectConst>();
  struct Field {
    const char* name;
    std::uint32_t Skin::*member;
  };
  static const Field fields[] = {
      {"accent", &Skin::accent},         {"accent_text", &Skin::accentText}, {"on_accent", &Skin::onAccent},
      {"secondary", &Skin::secondary},   {"on_secondary", &Skin::onSecondary},
      {"background", &Skin::background}, {"bar", &Skin::bar},                {"text", &Skin::text},
      {"muted", &Skin::muted},           {"error", &Skin::error},            {"success", &Skin::success},
  };
  bool accentTextGiven = false;
  for (const Field& f : fields) {
    JsonVariantConst v = colors[f.name];
    if (v.isNull()) continue;
    if (!hexColor(v.as<const char*>(), s.*(f.member))) return setError("a colour is not #RRGGBB");
    if (std::strcmp(f.name, "accent_text") == 0) accentTextGiven = true;
  }
  if (!accentTextGiven && !colors["accent"].isNull()) s.accentText = s.accent;

  out = s;
  return true;
}

}  // namespace pss
