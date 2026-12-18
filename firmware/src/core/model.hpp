// What the station knows of spools, materials and printers, as the device API
// answers it (docs/device-api.md), and the JSON on both sides of the wire.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace pss {

struct SpoolView {
  std::int64_t id = 0;
  std::string uuid;
  std::string material;
  std::string materialUuid;
  std::string brand;
  std::string type;
  std::string color;  // #RRGGBBAA
  float remainingG = 0;
  float fullG = 0;
  float emptyG = 0;
  std::string location;
  bool tagged = false;
  std::string toolPrinter;  // empty when not in a printer
  std::string tool;
};

struct MaterialRow {
  std::string uuid;
  std::string name;
  std::string brand;
  std::string type;
  std::string color;
  int spools = 0;
};

struct ToolRow {
  std::string id;
  std::string label;
  std::string kind;
  std::int64_t spoolId = 0;  // 0 when empty
  std::string color;
};

struct PrinterRow {
  std::string id;
  std::string name;
  std::string state;
  std::vector<ToolRow> tools;
};

struct EmptyWeight {
  std::string label;
  float grams = 0;
};

struct TagView {
  std::string format;  // "openprinttag", "blank", "foreign"
  std::string uid;
  std::string match;  // "link", "instance", "none"
  std::optional<SpoolView> spool;
  std::string materialName;
  std::string materialBrand;
  std::string materialColor;
};

// Prefs are the language and skin the extension holds for this station. A
// rev is empty for a built-in language or skin the extension has no file for;
// otherwise the station loads the file once per rev.
struct Prefs {
  std::string lang = "en";
  std::string langRev;
  std::string skin;
  std::string skinRev;
};

// FirmwareOffer is what the answer to a state post carries when the page
// offers this station a firmware image (core/ota.hpp).
struct FirmwareOffer {
  std::string version;
  std::int64_t size = 0;
  std::string sha256;     // 64 lowercase hex digits
  std::string signature;  // base64 of an ECDSA P-384 signature (DER)
};

struct Hello {
  std::string name;
  Prefs prefs;
  std::vector<EmptyWeight> emptyWeights;
};

struct AssetInfo {
  std::string id;  // language code or skin id
  std::string name;
};

struct Assets {
  std::vector<AssetInfo> languages;
  std::vector<AssetInfo> skins;
};

struct Selection {
  std::string kind;  // "spool" or "material"
  std::int64_t spoolId = 0;
  std::string material;
};

struct Plan {
  std::string token;
  std::vector<std::uint8_t> image;
  std::vector<int> changed;  // blocks that differ from the tag as it was
  int blockSize = 4;
};

// Problem is a refusal. code is the device API code, "http/<status>" for an
// answer without one, "net" when the server could not be reached, or "tls"
// when its certificate was not trusted (detail: the fingerprint it showed).
struct Problem {
  std::string code;
  std::string detail;
  int status = 0;
  int block = -1;  // TAG_VERIFY_FAILED: the first block that differed
  bool newCode = false;  // PAIRING_REQUIRED: the pairing code was guessed at, show a new one
};

template <typename T>
struct Result {
  std::optional<T> value;
  Problem problem;

  static Result ok(T v) { return Result{std::move(v), {}}; }
  static Result fail(Problem p) { return Result{std::nullopt, std::move(p)}; }
  explicit operator bool() const { return value.has_value(); }
};

struct Page {
  std::vector<MaterialRow> materials;
  std::vector<SpoolView> spools;
  int next = -1;  // offset of the next page, -1 when there is none
};

// ---- JSON (implemented with ArduinoJson in model.cpp) ----

bool parseSpool(const std::string& json, const char* member, SpoolView& out);
bool parseTag(const std::string& json, TagView& out);
bool parseHello(const std::string& json, Hello& out);
// parseState reads the answer to a state post: a waiting selection and the
// station's prefs, both optional.
// firmware, when given, gets a firmware image the page offers.
bool parseState(const std::string& json, std::optional<Selection>& selection, std::optional<Prefs>& prefs,
                std::optional<FirmwareOffer>* firmware = nullptr);
std::string resultBody(const std::string& station, const std::string& version, bool ok, const std::string& reason);
std::string chunkBody(const std::string& station, const std::string& sha256, std::int64_t offset);
bool parsePrefs(const std::string& json, Prefs& out);
bool parseAssets(const std::string& json, Assets& out);
bool parseMaterialPage(const std::string& json, Page& out);
bool parseSpoolPage(const std::string& json, Page& out);
bool parsePrinters(const std::string& json, std::vector<PrinterRow>& out);
bool parsePlan(const std::string& json, Plan& out);
Problem parseProblem(int status, const std::string& json);

// withKey adds the station key to a JSON object body, and the pairing code
// when one is given (hello while the station is not paired). Other bodies are
// returned unchanged.
std::string withKey(const std::string& body, const std::string& key, const std::string& pairCode);

// makeStationKey writes 32 random bytes as 64 lower-case hex digits; makeCode
// writes a random number below one million as 6 digits.
std::string makeStationKey(const std::uint8_t random[32]);
std::string makeCode(std::uint32_t random);
bool validStationKey(const std::string& key);

// helloBody sends the station's language and skin; changed says a person
// chose them on the station while it was offline, so they win.
std::string helloBody(const std::string& station, const std::string& firmware, const std::string& lang,
                      const std::string& skin, bool changed);
std::string prefsBody(const std::string& station, const std::string& lang, const std::string& skin);
std::string stateBody(const std::string& station, float grossG, bool stable, const std::string& tagUid,
                      const std::string& screen, std::int64_t spoolId);
std::string tagBody(const std::string& station, const std::string& uid, const std::vector<std::uint8_t>& memory,
                    std::int64_t spool, const std::string& token);
std::string weighBody(const std::string& station, float grossG, float emptyG);
std::string emptyBody(const std::string& station, const std::string& label, float grams);
bool parseEmptyWeights(const std::string& json, std::vector<EmptyWeight>& out);
std::string createBody(const std::string& station, const std::string& material, float grossG, float emptyG);
std::string assignBody(const std::string& printer, const std::string& tool);

// urlEncode escapes a query value.
std::string urlEncode(const std::string& s);

}  // namespace pss
