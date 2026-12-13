// Language and skin files on the station's flash (LittleFS on the spiffs
// partition): /lang/<code>.json and /skin/<id>.json, each with a .rev file
// beside it.
#pragma once

#include "core/flow.hpp"

namespace pss {

class FlashAssets : public AssetCache {
 public:
  // begin mounts the file system, formatting it on first use.
  bool begin();

  bool load(const std::string& kind, const std::string& id, std::string& rev, std::string& data) override;
  bool save(const std::string& kind, const std::string& id, const std::string& rev, const std::string& data) override;
  void remove(const std::string& kind, const std::string& id) override;

 private:
  bool mounted_ = false;
};

}  // namespace pss
