// The station's behaviour, free of hardware and screen code: what happens when
// a tag arrives, a weight settles, a person taps a button or the PCL page sends
// a spool. The worker task drives it; the screen draws its View.
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "core/i18n.hpp"
#include "core/model.hpp"
#include "core/skin.hpp"

namespace pss {

// StateAnswer is what a state post brings back.
struct StateAnswer {
  std::optional<Selection> selection;
  std::optional<Prefs> prefs;
  std::optional<FirmwareOffer> firmware;
};

// Backend is the device API. PclClient implements it over HTTPS; tests fake it.
class Backend {
 public:
  virtual ~Backend() = default;
  virtual Result<Hello> hello(const std::string& lang, const std::string& skin, bool prefsChanged) = 0;
  virtual Result<StateAnswer> state(float grossG, bool stable, const std::string& tagUid, const std::string& screen,
                                    std::int64_t spoolId) = 0;
  virtual Result<Assets> assets() = 0;
  virtual Result<Prefs> setPrefs(const std::string& lang, const std::string& skin) = 0;
  virtual Result<std::string> languageFile(const std::string& code) = 0;
  virtual Result<std::string> skinFile(const std::string& id) = 0;
  virtual Result<TagView> readTag(const std::string& uid, const std::vector<std::uint8_t>& memory) = 0;
  virtual Result<Page> materials(const std::string& query, int offset, bool inStock) = 0;
  virtual Result<Page> spools(const std::string& material, int offset) = 0;
  virtual Result<SpoolView> spool(std::int64_t id) = 0;
  virtual Result<std::vector<PrinterRow>> printers() = 0;
  virtual Result<SpoolView> weigh(std::int64_t id, float grossG, float emptyG) = 0;
  virtual Result<SpoolView> createSpool(const std::string& material, float grossG, float emptyG) = 0;
  // saveEmptyWeight keeps a weighed empty spool for every station; the
  // answer is the list the stations offer now.
  virtual Result<std::vector<EmptyWeight>> saveEmptyWeight(const std::string& label, float grams) = 0;
  // firmwareResult reports what became of an offered update.
  virtual Result<bool> firmwareResult(const std::string& version, bool ok, const std::string& reason) = 0;
  virtual Result<SpoolView> assign(std::int64_t id, const std::string& printer, const std::string& tool) = 0;
  virtual Result<SpoolView> unassign(std::int64_t id, const std::string& printer, const std::string& tool) = 0;
  virtual Result<Plan> plan(const std::string& uid, std::int64_t spool, const std::vector<std::uint8_t>& memory) = 0;
  virtual Result<TagView> confirm(const std::string& uid, const std::string& token,
                                  const std::vector<std::uint8_t>& memory) = 0;
};

// TagIo reaches the tag in the field. The NFC driver implements it.
class TagIo {
 public:
  virtual ~TagIo() = default;
  virtual bool writeBlock(int block, const std::uint8_t* data, int len) = 0;
  virtual bool readMemory(std::vector<std::uint8_t>& out) = 0;
};

// AssetCache keeps language and skin files on the station, so they work
// offline and after a restart. kind is "lang" or "skin".
class AssetCache {
 public:
  virtual ~AssetCache() = default;
  virtual bool load(const std::string& kind, const std::string& id, std::string& rev, std::string& data) = 0;
  virtual bool save(const std::string& kind, const std::string& id, const std::string& rev,
                    const std::string& data) = 0;
  virtual void remove(const std::string& kind, const std::string& id) = 0;
};

enum class Screen : std::uint8_t {
  home,
  spool,
  materials,
  spools,
  slots,
  empty_weight,
  writing,
  settings,
  look,
  setup,
  pairing
};

// PairState is how the server sees this station's key.
enum class PairState : std::uint8_t {
  paired,    // the key is the paired one
  required,  // not paired: the station shows its code until it is entered on the page
  refused    // paired with another key: unpair on the page, or make a new key here
};

const char* screenName(Screen s);

struct Message {
  T key = T::count_;  // count_: no message
  std::string detail;
  bool error = false;
};

struct View {
  std::uint32_t revision = 0;
  Screen screen = Screen::home;
  std::shared_ptr<const Catalog> texts = Catalog::builtin("en");
  Skin skin = builtinSkins().front();

  // The look screen: what can be chosen. Offline only the built-in ones.
  std::vector<AssetInfo> languages;
  std::vector<AssetInfo> skins;
  bool lookOffline = false;

  bool online = false;
  PairState pairing = PairState::paired;
  std::string stationName;

  float grossG = 0;
  bool stable = false;

  bool tagPresent = false;
  bool tagRead = false;
  std::string tagUid;
  std::string tagFormat;
  std::string tagMatch;
  std::string tagMaterial;  // what an unlinked OpenPrintTag says

  std::optional<SpoolView> spool;
  float bookedG = -1;  // the last booking for this spool, -1 for none

  std::string query;
  bool inStock = true;
  std::vector<MaterialRow> materials;
  int materialsNext = -1;
  std::optional<MaterialRow> material;
  std::vector<SpoolView> spools;
  int spoolsNext = -1;
  std::vector<PrinterRow> printers;
  std::vector<EmptyWeight> emptyWeights;

  int writeBlock = -1;  // the block being written, for the progress line
  int writeBlocks = 0;

  // A firmware update the page offers and this station takes (newer than it
  // runs, not put off), and how far its download is: -1 when none runs.
  std::optional<FirmwareOffer> update;
  int updatePercent = -1;

  bool busy = false;
  Message message;
};

class Flow {
 public:
  Flow(Backend& backend, TagIo& tags, AssetCache& cache) : backend_(backend), tags_(tags), cache_(cache) {}

  [[nodiscard]] const View& view() const { return view_; }

  // onChange is called after every change of the view, also in the middle of
  // a slow operation, so the screen can show progress.
  std::function<void()> onChange;

  // onPrefs is called when the language or skin changes, to keep them over
  // a restart. pending: chosen here while offline, not yet on the server.
  std::function<void(const std::string& lang, const std::string& skin, bool pending)> onPrefs;

  // onPairing is called with what the server said about the key. newCode:
  // the shown code was guessed at, the station must make a new one.
  std::function<void(PairState state, bool newCode)> onPairing;

  // boot shows the language and skin kept from the last run, from the cache
  // or built in, before the network is up.
  void boot(const std::string& lang, const std::string& skin, bool pending);
  void setOnline(bool online);
  // setRunning names the firmware version this station runs, for offers.
  void setRunning(const std::string& version) { running_ = version; }
  // putOffUpdate hides the offered version until another one is offered.
  void putOffUpdate();
  // updateProgress shows a running update, -1 when it ended.
  void updateProgress(int percent);

  // connect says hello; it sets the name, presets, language and skin.
  bool connect();

  // tick posts the live state every second while it changes and every ten
  // seconds otherwise, and opens a spool the page sent.
  void tick(std::uint32_t nowMs, float grossG, bool stable);

  // NFC events from the reader task.
  void tagArrived(const std::string& uid, const std::vector<std::uint8_t>& memory);
  void tagLeft();

  // What a person taps.
  void home();
  void back();
  void openSettings();
  void openLook();
  void chooseLanguage(std::size_t index);
  void chooseSkin(std::size_t index);
  void chooseSpool();
  void search(const std::string& query);
  void toggleStock();
  void moreMaterials();
  void pickMaterial(std::size_t index);
  void moreSpools();
  void pickSpool(std::size_t index);
  void addSpoolFromScale();
  // createSpool: pick a material, then make a new spool of it from the scale.
  void createSpool();
  void book();
  void pickEmptyWeight(float grams);
  // saveEmptySpool keeps the still weight on the scale as an empty spool
  // under a name (Settings, Scale). True when it was saved.
  bool saveEmptySpool(const std::string& label);
  // Empty spools from kMinEmptyG; the server takes 5 to 2000 g.
  static constexpr float kMinEmptyG = 5.0F;
  static constexpr float kMaxEmptyG = 2000.0F;
  void writeTag();
  void chooseSlot();
  void pickSlot(std::size_t printer, std::size_t tool);
  void takeOut();
  void dismissMessage();
  // setAutoBook: book a spool's weight by itself once it lies still on the
  // scale (an option of the station, off by default).
  void setAutoBook(bool on) { autoBook_ = on; }

  // A spool counts as on the scale from kOnScaleG, as taken off under
  // kOffScaleG; taking it off goes back to the start. Auto-booking books
  // again only when the weight moved by kAutoBookStepG.
  static constexpr float kOnScaleG = 50.0F;
  static constexpr float kOffScaleG = 20.0F;
  static constexpr float kAutoBookStepG = 2.0F;
  // A spool screen a tag was on closes kTagGoneMs after the tag left, unless
  // a spool lies on the scale.
  static constexpr std::uint32_t kTagGoneMs = 30000U;
  // say shows a message from outside the flow (the settings: tare, calibration).
  void say(T key, const std::string& detail, bool error) {
    view_.message = Message{key, detail, error};
    changed();
  }

 private:
  enum class Waiting : std::uint8_t { nothing, book, create };

  // onScale handles a spool put on and taken off the scale (tick).
  void onScale(float grossG, bool stable);

  bool creating_ = false;  // createSpool: the material picked next gets a new spool
  std::string running_;      // the firmware version this station runs
  std::string putOff_;       // an offered version put off on the screen
  void takeOffer(const std::optional<FirmwareOffer>& offer);
  bool autoBook_ = false;
  bool spoolOnScale_ = false;
  void onTagGone(std::uint32_t nowMs, float grossG);
  bool tagWasHere_ = false;           // a tag was on while this spool showed
  std::uint32_t tagGoneSince_ = 0;    // when it left, 0 while it is there
  std::int64_t autoBookedSpool_ = 0;
  float autoBookedG_ = 0;

  void changed() {
    ++view_.revision;
    if (onChange) onChange();
  }
  void show(Screen s);
  // pairingProblem handles PAIRING_REQUIRED and KEY_REFUSED: the station goes
  // offline and shows the pairing screen. It reports whether p was one.
  bool pairingProblem(const Problem& p);
  void fail(const Problem& p);
  void note(T key, const std::string& detail = "");
  void openSpool(const SpoolView& s);
  void loadSpool(std::int64_t id);
  void loadMaterials(bool append);
  void applyPrefs(const Prefs& p);
  bool useLanguage(const std::string& code, const std::string& rev);
  bool useSkin(const std::string& id, const std::string& rev);
  void keepPrefs(bool pending);

  Backend& backend_;
  TagIo& tags_;
  AssetCache& cache_;
  View view_;
  std::string langRev_;
  std::string skinRev_;
  bool prefsPending_ = false;
  std::vector<std::uint8_t> tagMemory_;
  Waiting waiting_ = Waiting::nothing;
  std::uint32_t lastPost_ = 0;
  bool posted_ = false;
  float postedG_ = 0;
  bool postedStable_ = false;
  std::string postedTag_;
  Screen postedScreen_ = Screen::home;
  Screen before_ = Screen::home;
};

}  // namespace pss
