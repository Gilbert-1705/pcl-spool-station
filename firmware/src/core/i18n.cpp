#include "core/i18n.hpp"

#include <ArduinoJson.h>

#include <cstring>

namespace pss {
namespace {

struct Entry {
  const char* key;
  const char* text[2];  // en, de
};

constexpr Entry kTable[] = {
#define PSS_TEXT(key, en, de) {#key, {en, de}},
#include "core/assets_gen.inc"
#undef PSS_TEXT
};

constexpr std::size_t kCount = static_cast<std::size_t>(T::count_);
static_assert(sizeof(kTable) / sizeof(kTable[0]) == kCount, "every key needs a row");

constexpr std::size_t kMaxText = 200;

int columnOf(const std::string& code) { return code == "de" ? 1 : 0; }

}  // namespace

const char* keyName(T key) {
  const auto i = static_cast<std::size_t>(key);
  return i < kCount ? kTable[i].key : "";
}

T keyOf(const std::string& name) {
  for (std::size_t i = 0; i < kCount; ++i) {
    if (name == kTable[i].key) return static_cast<T>(i);
  }
  return T::count_;
}

std::vector<LanguageInfo> builtinLanguages() {
  return {
#define PSS_LANG(code, name) {code, name},
#include "core/assets_gen.inc"
#undef PSS_LANG
  };
}

bool validLangCode(const std::string& code) {
  // ll, lll, ll-rr ... ll-rrrrrrrr
  std::size_t i = 0;
  while (i < code.size() && code[i] >= 'a' && code[i] <= 'z') ++i;
  if (i < 2 || i > 3) return false;
  if (i == code.size()) return true;
  if (code[i] != '-') return false;
  const std::size_t region = code.size() - i - 1;
  if (region < 2 || region > 8) return false;
  for (std::size_t j = i + 1; j < code.size(); ++j) {
    const char c = code[j];
    if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))) return false;
  }
  return true;
}

bool samePlaceholders(const std::string& text, const std::string& reference) {
  auto collect = [](const std::string& s, int& count) {
    count = 0;
    for (std::size_t i = 0; i < s.size(); ++i) {
      if (s[i] != '%') continue;
      if (i + 1 < s.size() && s[i + 1] == '%') {
        ++i;
        continue;
      }
      if (i + 1 < s.size() && s[i + 1] == 's') {
        ++count;
        ++i;
        continue;
      }
      return false;  // any other directive
    }
    return true;
  };
  int a = 0;
  int b = 0;
  return collect(text, a) && collect(reference, b) && a == b;
}

std::shared_ptr<const Catalog> Catalog::builtin(const std::string& code) {
  auto c = std::make_shared<Catalog>();
  c->base_ = columnOf(code);
  c->code_ = c->base_ == 1 ? "de" : "en";
  c->name_ = c->base_ == 1 ? "Deutsch" : "English";
  return c;
}

std::shared_ptr<const Catalog> Catalog::fromJson(const std::string& json, std::string* error) {
  auto setError = [error](const char* e) {
    if (error != nullptr) *error = e;
  };

  JsonDocument doc;
  if (deserializeJson(doc, json) != DeserializationError::Ok) {
    setError("not JSON");
    return nullptr;
  }
  if (std::strcmp(doc["format"] | "", "pss-lang/1") != 0) {
    setError("format is not pss-lang/1");
    return nullptr;
  }
  const std::string code = doc["code"] | "";
  if (!validLangCode(code)) {
    setError("bad language code");
    return nullptr;
  }
  JsonObjectConst texts = doc["texts"].as<JsonObjectConst>();
  if (texts.isNull()) {
    setError("no texts");
    return nullptr;
  }

  auto c = std::make_shared<Catalog>();
  c->code_ = code;
  c->name_ = doc["name"] | code.c_str();
  if (c->name_.size() > 40) c->name_.resize(40);
  c->base_ = columnOf(code);
  c->texts_.resize(kCount);

  for (JsonPairConst kv : texts) {
    const T key = keyOf(kv.key().c_str());
    const char* value = kv.value().as<const char*>();
    if (key == T::count_ || value == nullptr) {
      ++c->skipped_;
      continue;
    }
    std::string text = value;
    const std::size_t i = static_cast<std::size_t>(key);
    if (text.empty() || text.size() > kMaxText || !samePlaceholders(text, kTable[i].text[0])) {
      ++c->skipped_;
      continue;
    }
    if (text.find("%s") == std::string::npos) {
      // Shown as it is, not through printf: "%%" is just a percent sign.
      for (std::size_t p = text.find("%%"); p != std::string::npos; p = text.find("%%", p + 1)) text.erase(p, 1);
    }
    c->texts_[i] = text;
    ++c->translated_;
  }
  return c;
}

const char* Catalog::tr(T key) const {
  const auto i = static_cast<std::size_t>(key);
  if (i >= kCount) return "?";
  if (i < texts_.size() && !texts_[i].empty()) return texts_[i].c_str();
  return kTable[i].text[base_];
}

T errorKey(const std::string& code) {
  if (code == "station/UNKNOWN_SPOOL") return T::err_unknown_spool;
  if (code == "station/TAG_TOO_SMALL") return T::err_tag_too_small;
  if (code == "station/TAG_VERIFY_FAILED") return T::err_tag_verify;
  if (code == "station/PLAN_EXPIRED") return T::err_plan_expired;
  if (code == "station/MATERIALS_UNAVAILABLE") return T::err_materials_missing;
  if (code == "station/MATERIALS_REFUSED") return T::err_materials_refused;
  if (code == "station/TOOL_PRINTING") return T::err_tool_printing;
  if (code == "station/TOOL_BUSY") return T::err_tool_busy;
  if (code == "station/TOOL_LOADED") return T::err_tool_loaded;
  if (code == "station/TOOL_EMPTY") return T::err_tool_empty;
  if (code == "station/TOOL_FROM_NFC") return T::err_tool_nfc;
  if (code == "station/TOO_MANY_EMPTY_WEIGHTS") return T::err_too_many_empty;
  if (code == "http/401" || code == "http/403") return T::err_unauthorized;
  if (code == "net") return T::err_network;
  if (code == "tls") return T::err_tls;

  return T::err_bad_request;
}

}  // namespace pss
