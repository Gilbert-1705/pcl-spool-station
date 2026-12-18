#include "core/model.hpp"

#include <ArduinoJson.h>

#include <cstdio>

#include "core/codec.hpp"

namespace pss {
namespace {

std::string str(JsonVariantConst v) {
  const char* s = v.as<const char*>();
  return s != nullptr ? s : "";
}

void readPrefs(JsonObjectConst o, Prefs& p) {
  if (!o["lang"].isNull()) p.lang = str(o["lang"]);
  p.langRev = str(o["lang_rev"]);
  if (!o["skin"].isNull()) p.skin = str(o["skin"]);
  p.skinRev = str(o["skin_rev"]);
}

void readSpool(JsonObjectConst o, SpoolView& s) {
  s.id = o["id"] | static_cast<std::int64_t>(0);
  s.uuid = str(o["uuid"]);
  s.material = str(o["material"]);
  s.materialUuid = str(o["material_uuid"]);
  s.brand = str(o["brand"]);
  s.type = str(o["type"]);
  s.color = str(o["color"]);
  s.remainingG = o["remaining_g"] | 0.0F;
  s.fullG = o["full_g"] | 0.0F;
  s.emptyG = o["empty_g"] | 0.0F;
  s.location = str(o["location"]);
  s.tagged = o["tagged"] | false;
  s.toolPrinter.clear();
  s.tool.clear();
  if (o["tool"].is<JsonObjectConst>()) {
    s.toolPrinter = str(o["tool"]["printer"]);
    s.tool = str(o["tool"]["tool"]);
  }
}

int nextOf(JsonVariantConst v) { return v.is<int>() ? v.as<int>() : -1; }

template <typename Fill>
std::string build(Fill fill) {
  JsonDocument doc;
  fill(doc);
  std::string out;
  serializeJson(doc, out);
  return out;
}

}  // namespace

bool parseSpool(const std::string& json, const char* member, SpoolView& out) {
  JsonDocument doc;
  if (deserializeJson(doc, json)) return false;
  JsonObjectConst o = member != nullptr ? doc[member].as<JsonObjectConst>() : doc.as<JsonObjectConst>();
  if (o.isNull()) return false;
  readSpool(o, out);
  return out.id > 0;
}

bool parseTag(const std::string& json, TagView& out) {
  JsonDocument doc;
  if (deserializeJson(doc, json)) return false;
  out.format = str(doc["format"]);
  out.uid = str(doc["uid"]);
  out.match = str(doc["match"]);
  out.spool.reset();
  if (doc["spool"].is<JsonObjectConst>()) {
    SpoolView s;
    readSpool(doc["spool"].as<JsonObjectConst>(), s);
    out.spool = s;
  }
  out.materialName = str(doc["material"]["name"]);
  out.materialBrand = str(doc["material"]["brand"]);
  out.materialColor = str(doc["material"]["color"]);
  return !out.format.empty();
}

bool parseHello(const std::string& json, Hello& out) {
  JsonDocument doc;
  if (deserializeJson(doc, json)) return false;
  out.name = str(doc["name"]);
  readPrefs(doc.as<JsonObjectConst>(), out.prefs);
  out.emptyWeights.clear();
  for (JsonObjectConst w : doc["empty_weights"].as<JsonArrayConst>()) {
    out.emptyWeights.push_back({str(w["label"]), w["grams"] | 0.0F});
  }
  return !out.name.empty();
}

bool parseState(const std::string& json, std::optional<Selection>& selection, std::optional<Prefs>& prefs,
                std::optional<FirmwareOffer>* firmware) {
  JsonDocument doc;
  if (deserializeJson(doc, json)) return false;
  selection.reset();
  prefs.reset();
  if (firmware != nullptr) {
    firmware->reset();
    if (doc["firmware"].is<JsonObjectConst>()) {
      FirmwareOffer o;
      o.version = str(doc["firmware"]["version"]);
      o.size = doc["firmware"]["size"] | static_cast<std::int64_t>(0);
      o.sha256 = str(doc["firmware"]["sha256"]);
      o.signature = str(doc["firmware"]["signature"]);
      *firmware = o;
    }
  }
  if (doc["selection"].is<JsonObjectConst>()) {
    Selection s;
    s.kind = str(doc["selection"]["kind"]);
    s.spoolId = doc["selection"]["spool_id"] | static_cast<std::int64_t>(0);
    s.material = str(doc["selection"]["material"]);
    selection = s;
  }
  if (doc["prefs"].is<JsonObjectConst>()) {
    Prefs p;
    readPrefs(doc["prefs"].as<JsonObjectConst>(), p);
    prefs = p;
  }
  return true;
}

bool parsePrefs(const std::string& json, Prefs& out) {
  JsonDocument doc;
  if (deserializeJson(doc, json)) return false;
  readPrefs(doc.as<JsonObjectConst>(), out);
  return true;
}

bool parseAssets(const std::string& json, Assets& out) {
  JsonDocument doc;
  if (deserializeJson(doc, json)) return false;
  out.languages.clear();
  out.skins.clear();
  for (JsonObjectConst r : doc["languages"].as<JsonArrayConst>()) out.languages.push_back({str(r["code"]), str(r["name"])});
  for (JsonObjectConst r : doc["skins"].as<JsonArrayConst>()) out.skins.push_back({str(r["id"]), str(r["name"])});
  return true;
}

bool parseMaterialPage(const std::string& json, Page& out) {
  JsonDocument doc;
  if (deserializeJson(doc, json)) return false;
  out.materials.clear();
  for (JsonObjectConst r : doc["rows"].as<JsonArrayConst>()) {
    out.materials.push_back(
        {str(r["uuid"]), str(r["name"]), str(r["brand"]), str(r["type"]), str(r["color"]), r["spools"] | 0});
  }
  out.next = nextOf(doc["next"]);
  return true;
}

bool parseSpoolPage(const std::string& json, Page& out) {
  JsonDocument doc;
  if (deserializeJson(doc, json)) return false;
  out.spools.clear();
  for (JsonObjectConst r : doc["rows"].as<JsonArrayConst>()) {
    SpoolView s;
    readSpool(r, s);
    out.spools.push_back(s);
  }
  out.next = nextOf(doc["next"]);
  return true;
}

bool parsePrinters(const std::string& json, std::vector<PrinterRow>& out) {
  JsonDocument doc;
  if (deserializeJson(doc, json)) return false;
  out.clear();
  for (JsonObjectConst p : doc["printers"].as<JsonArrayConst>()) {
    PrinterRow row{str(p["id"]), str(p["name"]), str(p["state"]), {}};
    for (JsonObjectConst t : p["tools"].as<JsonArrayConst>()) {
      row.tools.push_back({str(t["id"]), str(t["label"]), str(t["kind"]),
                           t["spool_id"] | static_cast<std::int64_t>(0), str(t["color"])});
    }
    out.push_back(row);
  }
  return true;
}

bool parsePlan(const std::string& json, Plan& out) {
  JsonDocument doc;
  if (deserializeJson(doc, json)) return false;
  out.token = str(doc["token"]);
  out.blockSize = doc["block_size"] | 4;
  out.changed.clear();
  for (JsonVariantConst b : doc["changed"].as<JsonArrayConst>()) out.changed.push_back(b.as<int>());
  if (!base64Decode(str(doc["image"]), out.image)) return false;
  return !out.token.empty() && !out.image.empty() && out.blockSize > 0 &&
         out.image.size() % static_cast<std::size_t>(out.blockSize) == 0;
}

Problem parseProblem(int status, const std::string& json) {
  Problem p;
  p.status = status;
  JsonDocument doc;
  if (!deserializeJson(doc, json)) {
    p.code = str(doc["code"]);
    p.detail = str(doc["detail"]);
    if (p.detail.empty()) p.detail = str(doc["title"]);
    p.block = doc["params"]["block"] | -1;
    p.newCode = doc["params"]["new_code"] | false;
  }
  if (p.code.empty()) p.code = "http/" + std::to_string(status);
  return p;
}

std::string withKey(const std::string& body, const std::string& key, const std::string& pairCode) {
  JsonDocument doc;
  if (body.empty() || deserializeJson(doc, body) || !doc.is<JsonObject>()) return body;
  doc["key"] = key;
  if (!pairCode.empty()) doc["pair_code"] = pairCode;
  std::string out;
  serializeJson(doc, out);
  return out;
}

std::string makeStationKey(const std::uint8_t random[32]) {
  static constexpr char kHex[] = "0123456789abcdef";
  std::string out;
  for (int i = 0; i < 32; ++i) {
    out += kHex[random[i] >> 4];
    out += kHex[random[i] & 0x0F];
  }
  return out;
}

std::string makeCode(std::uint32_t random) {
  char buf[8];
  std::snprintf(buf, sizeof(buf), "%06u", static_cast<unsigned>(random % 1000000U));
  return buf;
}

bool validStationKey(const std::string& key) {
  if (key.size() != 64) return false;
  for (const char c : key) {
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
  }
  return true;
}

std::string helloBody(const std::string& station, const std::string& firmware, const std::string& lang,
                      const std::string& skin, bool changed) {
  return build([&](JsonDocument& d) {
    d["station"] = station;
    d["firmware"] = firmware;
    d["lang"] = lang;
    d["skin"] = skin;
    if (changed) d["prefs_changed"] = true;
    d["nfc"]["chip"] = "ST25R3916";
    d["nfc"]["tag_types"].add("iso15693");
  });
}

std::string stateBody(const std::string& station, float grossG, bool stable, const std::string& tagUid,
                      const std::string& screen, std::int64_t spoolId) {
  return build([&](JsonDocument& d) {
    d["station"] = station;
    d["gross_g"] = grossG;
    d["stable"] = stable;
    if (tagUid.empty()) {
      d["tag"] = nullptr;
    } else {
      d["tag"]["uid"] = tagUid;
    }
    d["screen"] = screen;
    if (spoolId > 0) d["spool_id"] = spoolId;
  });
}

std::string tagBody(const std::string& station, const std::string& uid, const std::vector<std::uint8_t>& memory,
                    std::int64_t spool, const std::string& token) {
  return build([&](JsonDocument& d) {
    d["station"] = station;
    d["uid"] = uid;
    d["memory"] = base64Encode(memory);
    if (spool > 0) d["spool"] = spool;
    if (!token.empty()) d["token"] = token;
  });
}

std::string prefsBody(const std::string& station, const std::string& lang, const std::string& skin) {
  return build([&](JsonDocument& d) {
    d["station"] = station;
    if (!lang.empty()) d["lang"] = lang;
    if (!skin.empty()) d["skin"] = skin;
  });
}

std::string weighBody(const std::string& station, float grossG, float emptyG) {
  return build([&](JsonDocument& d) {
    d["station"] = station;
    d["gross_g"] = grossG;
    if (emptyG > 0) d["empty_g"] = emptyG;
  });
}

std::string resultBody(const std::string& station, const std::string& version, bool ok, const std::string& reason) {
  return build([&](JsonDocument& d) {
    d["station"] = station;
    d["version"] = version;
    d["ok"] = ok;
    d["reason"] = reason;
  });
}

std::string chunkBody(const std::string& station, const std::string& sha256, std::int64_t offset) {
  return build([&](JsonDocument& d) {
    d["station"] = station;
    d["sha256"] = sha256;
    d["offset"] = offset;
  });
}

std::string emptyBody(const std::string& station, const std::string& label, float grams) {
  return build([&](JsonDocument& d) {
    d["station"] = station;
    d["label"] = label;
    d["grams"] = grams;
  });
}

bool parseEmptyWeights(const std::string& json, std::vector<EmptyWeight>& out) {
  JsonDocument doc;
  if (deserializeJson(doc, json) || !doc["empty_weights"].is<JsonArrayConst>()) return false;
  out.clear();
  for (JsonObjectConst w : doc["empty_weights"].as<JsonArrayConst>()) {
    out.push_back({str(w["label"]), w["grams"] | 0.0F});
  }
  return true;
}

std::string createBody(const std::string& station, const std::string& material, float grossG, float emptyG) {
  return build([&](JsonDocument& d) {
    d["station"] = station;
    d["material"] = material;
    d["gross_g"] = grossG;
    d["empty_g"] = emptyG;
  });
}

std::string assignBody(const std::string& printer, const std::string& tool) {
  return build([&](JsonDocument& d) {
    d["printer"] = printer;
    d["tool"] = tool;
  });
}

std::string urlEncode(const std::string& s) {
  static constexpr char kHex[] = "0123456789ABCDEF";
  std::string out;
  for (const unsigned char c : s) {
    if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' ||
        c == '.' || c == '~') {
      out += static_cast<char>(c);
    } else {
      out += '%';
      out += kHex[c >> 4];
      out += kHex[c & 15];
    }
  }
  return out;
}

}  // namespace pss
