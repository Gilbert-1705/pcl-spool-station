// Every text the station shows. A text is a key; the words come from a
// Catalog. English and German are built in (lang/en.json, lang/de.json);
// further languages come as language files from the extension and are kept on
// the station. A language file only needs the texts it translates: the rest
// stay English.
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace pss {

enum class T : std::uint16_t {
#define PSS_TEXT(key, en, de) key,
#include "core/assets_gen.inc"
#undef PSS_TEXT
  count_
};

// keyName is the key as language files spell it ("home_title").
const char* keyName(T key);

// keyOf finds a key by name; it returns T::count_ for an unknown name.
T keyOf(const std::string& name);

struct LanguageInfo {
  std::string code;
  std::string name;
};

// builtinLanguages lists the languages compiled into the firmware.
std::vector<LanguageInfo> builtinLanguages();

// validLangCode accepts "fr", "pt-br" and the like: lower case, 2 or 3
// letters, an optional region.
bool validLangCode(const std::string& code);

class Catalog {
 public:
  // builtin returns English, German, or English for any other code.
  static std::shared_ptr<const Catalog> builtin(const std::string& code);

  // fromJson reads a language file (format pss-lang/1). Its texts lie over
  // the built-in language of the same code, or English. A text whose
  // placeholders differ from the English one is skipped, since the screens
  // fill placeholders in. It returns null and sets error for a file it cannot
  // use.
  static std::shared_ptr<const Catalog> fromJson(const std::string& json, std::string* error = nullptr);

  [[nodiscard]] const char* tr(T key) const;
  [[nodiscard]] const std::string& code() const { return code_; }
  [[nodiscard]] const std::string& name() const { return name_; }
  // translated counts the texts the file brought; skipped those it dropped.
  [[nodiscard]] std::size_t translated() const { return translated_; }
  [[nodiscard]] std::size_t skipped() const { return skipped_; }

 private:
  std::string code_;
  std::string name_;
  int base_ = 0;                    // column of the built-in table
  std::vector<std::string> texts_;  // per key; empty: use the base
  std::size_t translated_ = 0;
  std::size_t skipped_ = 0;
};

// samePlaceholders reports whether text fills in the same %s as reference
// and has no other format directive ("%%" is a plain percent sign).
bool samePlaceholders(const std::string& text, const std::string& reference);

// errorKey maps a device API problem code ("station/...") to a key.
T errorKey(const std::string& code);

}  // namespace pss
