// A skin is the station's colours. Four are built in (skins/*.json); more come
// as skin files from the extension and are kept on the station.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace pss {

struct Skin {
  std::string id;
  std::string name;
  std::uint32_t accent = 0;        // buttons, highlights
  std::uint32_t accentText = 0;    // the accent used as text on the background
  std::uint32_t onAccent = 0;      // text on accent
  std::uint32_t secondary = 0;     // secondary buttons, surfaces
  std::uint32_t onSecondary = 0;   // text on secondary
  std::uint32_t background = 0;
  std::uint32_t bar = 0;           // the title bar
  std::uint32_t text = 0;
  std::uint32_t muted = 0;         // hints, second lines
  std::uint32_t error = 0;
  std::uint32_t success = 0;
};

// builtinSkins lists the skins compiled in; the first is the default.
const std::vector<Skin>& builtinSkins();

// builtinSkin returns the built-in skin with id, or the default.
const Skin& builtinSkin(const std::string& id);
bool isBuiltinSkin(const std::string& id);

bool validSkinId(const std::string& id);

// parseSkin reads a skin file (format pss-skin/1). Colours it leaves out come
// from the default skin. It returns false and sets error for a file it cannot
// use.
bool parseSkin(const std::string& json, Skin& out, std::string* error = nullptr);

}  // namespace pss
