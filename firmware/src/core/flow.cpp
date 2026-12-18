#include "core/flow.hpp"

#include <cmath>

#include "core/codec.hpp"
#include "core/ota.hpp"

namespace pss {

const char* screenName(Screen s) {
  switch (s) {
    case Screen::home: return "home";
    case Screen::spool: return "spool";
    case Screen::materials: return "materials";
    case Screen::spools: return "spools";
    case Screen::slots: return "slots";
    case Screen::empty_weight: return "empty_weight";
    case Screen::writing: return "writing";
    case Screen::settings: return "settings";
    case Screen::look: return "look";
    case Screen::setup: return "setup";
    case Screen::pairing: return "pairing";
  }
  return "home";
}

void Flow::setOnline(bool online) {
  if (view_.online != online) {
    view_.online = online;
    changed();
  }
}

bool Flow::connect() {
  auto r = backend_.hello(view_.texts->code(), view_.skin.id, prefsPending_);
  if (!r) {
    setOnline(false);
    if (pairingProblem(r.problem)) return false;
    // Say once why the station stays offline: the certificate, or where the
    // connection failed (name, address and port, TLS error). A new reason is
    // said again.
    const bool said = view_.message.error && view_.message.key == errorKey(r.problem.code) &&
                      view_.message.detail == r.problem.detail;
    if ((r.problem.code == "tls" || r.problem.code == "net") && !said) fail(r.problem);
    return false;
  }

  view_.stationName = r.value->name;
  view_.emptyWeights = r.value->emptyWeights;
  view_.online = true;
  if (view_.pairing != PairState::paired) {
    view_.pairing = PairState::paired;
    if (view_.screen == Screen::pairing) view_.screen = Screen::home;
  }
  if (onPairing) onPairing(PairState::paired, false);
  const bool wasPending = prefsPending_;
  prefsPending_ = false;
  applyPrefs(r.value->prefs);
  if (wasPending) keepPrefs(false);
  changed();
  return true;
}

void Flow::boot(const std::string& lang, const std::string& skin, bool pending) {
  prefsPending_ = pending;

  std::string rev;
  std::string data;
  std::shared_ptr<const Catalog> texts;
  if (cache_.load("lang", lang, rev, data)) texts = Catalog::fromJson(data);
  if (texts && texts->code() == lang) {
    view_.texts = texts;
    langRev_ = rev;
  } else {
    view_.texts = Catalog::builtin(lang);
    langRev_.clear();
  }

  Skin s;
  if (cache_.load("skin", skin, rev, data) && parseSkin(data, s) && s.id == skin) {
    view_.skin = s;
    skinRev_ = rev;
  } else {
    view_.skin = builtinSkin(skin);
    skinRev_.clear();
  }
  changed();
}

bool Flow::useLanguage(const std::string& code, const std::string& rev) {
  if (code == view_.texts->code() && rev == langRev_) return false;

  if (rev.empty()) {
    // Built in, or the server has no file for it: nothing to load.
    auto builtin = Catalog::builtin(code);
    if (builtin->code() == view_.texts->code() && langRev_.empty()) return false;
    view_.texts = builtin;
    langRev_.clear();
    cache_.remove("lang", code);
    return true;
  }

  std::string cachedRev;
  std::string data;
  std::shared_ptr<const Catalog> texts;
  if (cache_.load("lang", code, cachedRev, data) && cachedRev == rev) texts = Catalog::fromJson(data);
  if (!texts) {
    auto r = backend_.languageFile(code);
    if (!r) {
      fail(r.problem);
      return false;
    }
    std::string why;
    texts = Catalog::fromJson(*r.value, &why);
    if (!texts || texts->code() != code) {
      view_.message = Message{T::err_pack, why.empty() ? code : why, true};
      return false;
    }
    cache_.save("lang", code, rev, *r.value);
  }
  view_.texts = texts;
  langRev_ = rev;
  return true;
}

bool Flow::useSkin(const std::string& id, const std::string& rev) {
  if (id.empty() || (id == view_.skin.id && rev == skinRev_)) return false;

  if (rev.empty()) {
    if (builtinSkin(id).id == view_.skin.id && skinRev_.empty()) return false;
    view_.skin = builtinSkin(id);
    skinRev_.clear();
    cache_.remove("skin", id);
    return true;
  }

  std::string cachedRev;
  std::string data;
  Skin s;
  bool ok = cache_.load("skin", id, cachedRev, data) && cachedRev == rev && parseSkin(data, s) && s.id == id;
  if (!ok) {
    auto r = backend_.skinFile(id);
    if (!r) {
      fail(r.problem);
      return false;
    }
    std::string why;
    if (!parseSkin(*r.value, s, &why) || s.id != id) {
      view_.message = Message{T::err_pack, why.empty() ? id : why, true};
      return false;
    }
    cache_.save("skin", id, rev, *r.value);
  }
  view_.skin = s;
  skinRev_ = rev;
  return true;
}

void Flow::applyPrefs(const Prefs& p) {
  bool any = useLanguage(p.lang.empty() ? "en" : p.lang, p.langRev);
  any = useSkin(p.skin, p.skinRev) || any;
  if (any) keepPrefs(false);
  changed();
}

void Flow::keepPrefs(bool pending) {
  prefsPending_ = pending;
  if (onPrefs) onPrefs(view_.texts->code(), view_.skin.id, pending);
}

void Flow::openLook() {
  view_.languages.clear();
  view_.skins.clear();
  view_.lookOffline = true;
  view_.busy = true;
  show(Screen::look);

  if (view_.online) {
    auto r = backend_.assets();
    if (r) {
      view_.languages = r.value->languages;
      view_.skins = r.value->skins;
      view_.lookOffline = false;
    } else if (r.problem.code != "net") {
      fail(r.problem);
    }
  }

  if (view_.lookOffline) {
    for (const LanguageInfo& l : builtinLanguages()) view_.languages.push_back({l.code, l.name});
    for (const Skin& s : builtinSkins()) view_.skins.push_back({s.id, s.name});
  }
  view_.busy = false;
  changed();
}

void Flow::chooseLanguage(std::size_t index) {
  if (index >= view_.languages.size()) return;
  const std::string code = view_.languages[index].id;

  if (!view_.lookOffline) {
    view_.busy = true;
    changed();
    auto r = backend_.setPrefs(code, "");
    view_.busy = false;
    if (r) {
      applyPrefs(*r.value);
      return;
    }
    if (r.problem.code != "net") {
      fail(r.problem);
      return;
    }
    view_.lookOffline = true;
  }

  // Offline: built-in languages only, sent to the server on the next hello.
  view_.texts = Catalog::builtin(code);
  langRev_.clear();
  keepPrefs(true);
  changed();
}

void Flow::chooseSkin(std::size_t index) {
  if (index >= view_.skins.size()) return;
  const std::string id = view_.skins[index].id;

  if (!view_.lookOffline) {
    view_.busy = true;
    changed();
    auto r = backend_.setPrefs("", id);
    view_.busy = false;
    if (r) {
      applyPrefs(*r.value);
      return;
    }
    if (r.problem.code != "net") {
      fail(r.problem);
      return;
    }
    view_.lookOffline = true;
  }

  view_.skin = builtinSkin(id);
  skinRev_.clear();
  keepPrefs(true);
  changed();
}

void Flow::show(Screen s) {
  if (view_.screen != s) {
    before_ = view_.screen;
    view_.screen = s;
  }
  changed();
}

bool Flow::pairingProblem(const Problem& p) {
  PairState state;
  if (p.code == "station/PAIRING_REQUIRED") {
    state = PairState::required;
  } else if (p.code == "station/KEY_REFUSED") {
    state = PairState::refused;
  } else {
    return false;
  }

  view_.busy = false;
  view_.online = false;
  view_.pairing = state;
  view_.message = Message{};
  if (view_.screen != Screen::settings && view_.screen != Screen::look) show(Screen::pairing);
  if (onPairing) onPairing(state, p.newCode);
  changed();
  return true;
}

void Flow::fail(const Problem& p) {
  if (pairingProblem(p)) return;
  view_.busy = false;
  T key = errorKey(p.code);
  // A text with a gap for the detail reads wrong without one.
  if (key == T::err_tool_loaded && p.detail.empty()) key = T::err_tool_loaded_other;
  view_.message = Message{key, p.detail, true};
  if (p.code == "net" || p.code == "tls") view_.online = false;
  changed();
}

void Flow::note(T key, const std::string& detail) {
  view_.message = Message{key, detail, false};
  changed();
}

void Flow::dismissMessage() {
  view_.message = Message{};
  changed();
}

void Flow::onScale(float grossG, bool stable) {
  if (view_.screen != Screen::spool || !view_.spool) {
    spoolOnScale_ = false;
    return;
  }
  if (grossG >= kOnScaleG && stable) {
    spoolOnScale_ = true;
    const bool again = autoBookedSpool_ != view_.spool->id || std::fabs(grossG - autoBookedG_) >= kAutoBookStepG;
    if (autoBook_ && !view_.busy && again) {
      autoBookedSpool_ = view_.spool->id;
      autoBookedG_ = grossG;
      book();
    }
  } else if (spoolOnScale_ && grossG < kOffScaleG) {
    // The spool was taken off: back to the start for the next one.
    spoolOnScale_ = false;
    autoBookedSpool_ = 0;
    home();
  }
}

void Flow::onTagGone(std::uint32_t nowMs, float grossG) {
  if (view_.screen != Screen::spool || !view_.spool) {
    tagWasHere_ = false;
    tagGoneSince_ = 0;
    return;
  }
  if (view_.tagPresent) {
    tagWasHere_ = true;
    tagGoneSince_ = 0;
    return;
  }
  if (!tagWasHere_ || grossG >= kOnScaleG || view_.busy) {
    tagGoneSince_ = 0;
    return;
  }
  if (tagGoneSince_ == 0) {
    tagGoneSince_ = nowMs | 1U;  // 0 means "not gone"
  } else if (nowMs - tagGoneSince_ >= kTagGoneMs) {
    // The tag was taken away and nothing lies on the scale: back to the start.
    tagWasHere_ = false;
    tagGoneSince_ = 0;
    spoolOnScale_ = false;
    autoBookedSpool_ = 0;
    home();
  }
}

void Flow::tick(std::uint32_t nowMs, float grossG, bool stable) {
  if (std::fabs(grossG - view_.grossG) >= 0.1F || stable != view_.stable) {
    view_.grossG = grossG;
    view_.stable = stable;
    changed();
  }

  onScale(grossG, stable);
  onTagGone(nowMs, grossG);

  const bool moved = !posted_ || std::fabs(grossG - postedG_) >= 0.5F || stable != postedStable_ ||
                     view_.tagUid != postedTag_ || view_.screen != postedScreen_;
  const std::uint32_t every = moved ? 1000U : 10000U;
  if (posted_ && nowMs - lastPost_ < every) return;

  const std::int64_t spoolId = view_.spool ? view_.spool->id : 0;
  auto r = backend_.state(grossG, stable, view_.tagPresent ? view_.tagUid : "", screenName(view_.screen), spoolId);
  lastPost_ = nowMs;

  if (!r) {
    setOnline(false);
    posted_ = true;  // try again after the interval, not on every tick
    pairingProblem(r.problem);
    return;
  }

  setOnline(true);
  posted_ = true;
  postedG_ = grossG;
  postedStable_ = stable;
  postedTag_ = view_.tagUid;
  postedScreen_ = view_.screen;

  if (r.value->prefs && !prefsPending_) applyPrefs(*r.value->prefs);
  takeOffer(r.value->firmware);

  const auto& sel = r.value->selection;
  if (sel && sel->kind == "spool" && sel->spoolId > 0 && view_.screen != Screen::writing) {
    loadSpool(sel->spoolId);
  }
}

void Flow::takeOffer(const std::optional<FirmwareOffer>& offer) {
  std::optional<FirmwareOffer> next;
  if (offer && offer->version != putOff_ && versionNewer(offer->version, running_) && offerValid(*offer)) next = offer;
  const bool same = next.has_value() == view_.update.has_value() &&
                    (!next || (next->version == view_.update->version && next->sha256 == view_.update->sha256));
  if (same) return;
  view_.update = next;
  changed();
}

void Flow::putOffUpdate() {
  if (!view_.update) return;
  putOff_ = view_.update->version;
  view_.update.reset();
  changed();
}

void Flow::updateProgress(int percent) {
  if (view_.updatePercent == percent) return;
  view_.updatePercent = percent;
  changed();
}

void Flow::tagArrived(const std::string& uid, const std::vector<std::uint8_t>& memory) {
  if (view_.screen == Screen::writing) return;  // the writer owns the tag

  view_.tagPresent = true;
  view_.tagUid = uid;
  view_.tagRead = false;
  tagMemory_ = memory;
  view_.busy = true;
  changed();

  auto r = backend_.readTag(uid, memory);
  view_.busy = false;
  if (!r) {
    fail(r.problem);
    return;
  }

  const TagView& t = *r.value;
  view_.tagRead = true;
  view_.tagFormat = t.format;
  view_.tagMatch = t.match;
  view_.tagMaterial = t.materialName.empty() ? "" : t.materialBrand + " " + t.materialName;

  if (t.spool) {
    openSpool(*t.spool);
    return;
  }

  // An unknown tag: keep a spool the person already chose, so they can write
  // it to this tag; otherwise go choose one.
  if (!view_.spool) show(Screen::spool);
  changed();
}

void Flow::tagLeft() {
  if (!view_.tagPresent) return;
  if (view_.screen == Screen::writing) return;

  view_.tagPresent = false;
  view_.tagRead = false;
  view_.tagUid.clear();
  view_.tagFormat.clear();
  view_.tagMatch.clear();
  view_.tagMaterial.clear();
  tagMemory_.clear();
  changed();
}

void Flow::openSpool(const SpoolView& s) {
  if (!view_.spool || view_.spool->id != s.id) view_.bookedG = -1;
  view_.spool = s;
  waiting_ = Waiting::nothing;
  show(Screen::spool);
}

void Flow::loadSpool(std::int64_t id) {
  view_.busy = true;
  changed();
  auto r = backend_.spool(id);
  view_.busy = false;
  if (!r) {
    fail(r.problem);
    return;
  }
  openSpool(*r.value);
}

void Flow::home() {
  creating_ = false;
  view_.spool.reset();
  view_.bookedG = -1;
  view_.material.reset();
  waiting_ = Waiting::nothing;
  view_.message = Message{};
  show(view_.pairing == PairState::paired ? Screen::home : Screen::pairing);
}

void Flow::back() {
  switch (view_.screen) {
    case Screen::spools:
      show(Screen::materials);
      break;
    case Screen::look:
      // Back to where it was opened: the settings, or the setup screen
      // (which is the home screen while the station has no server yet).
      show(before_ == Screen::settings ? Screen::settings : Screen::home);
      break;
    case Screen::materials:
    case Screen::settings:
      show(view_.spool ? Screen::spool : Screen::home);
      break;
    case Screen::slots:
    case Screen::empty_weight:
      waiting_ = Waiting::nothing;
      show(view_.spool ? Screen::spool : Screen::home);
      break;
    default:
      home();
  }
}

void Flow::openSettings() { show(Screen::settings); }

void Flow::loadMaterials(bool append) {
  view_.busy = true;
  changed();
  const int offset = append && view_.materialsNext > 0 ? view_.materialsNext : 0;
  auto r = backend_.materials(view_.query, offset, view_.inStock);
  view_.busy = false;
  if (!r) {
    fail(r.problem);
    return;
  }
  if (!append) view_.materials.clear();
  for (auto& m : r.value->materials) view_.materials.push_back(m);
  view_.materialsNext = r.value->next;
  changed();
}

void Flow::createSpool() {
  chooseSpool();
  creating_ = true;
}

void Flow::chooseSpool() {
  creating_ = false;
  view_.material.reset();
  show(Screen::materials);
  loadMaterials(false);
}

void Flow::search(const std::string& query) {
  view_.query = query;
  loadMaterials(false);
}

void Flow::toggleStock() {
  view_.inStock = !view_.inStock;
  loadMaterials(false);
}

void Flow::moreMaterials() {
  if (view_.materialsNext > 0) loadMaterials(true);
}

void Flow::pickMaterial(std::size_t index) {
  if (index >= view_.materials.size()) return;
  view_.material = view_.materials[index];
  view_.spools.clear();
  view_.spoolsNext = -1;
  show(Screen::spools);
  moreSpools();
  if (creating_) {
    // From "New spool": straight on to the new spool. If the weight is not
    // still yet, the spools of the material stay on show with the hint and
    // "New spool from the scale" for a second try.
    creating_ = false;
    addSpoolFromScale();
  }
}

void Flow::moreSpools() {
  if (!view_.material) return;
  view_.busy = true;
  changed();
  const int offset = view_.spoolsNext > 0 ? view_.spoolsNext : 0;
  auto r = backend_.spools(view_.material->uuid, offset);
  view_.busy = false;
  if (!r) {
    fail(r.problem);
    return;
  }
  for (auto& s : r.value->spools) view_.spools.push_back(s);
  view_.spoolsNext = r.value->next;
  changed();
}

void Flow::pickSpool(std::size_t index) {
  if (index >= view_.spools.size()) return;
  openSpool(view_.spools[index]);
}

void Flow::addSpoolFromScale() {
  if (!view_.material) return;
  if (!view_.stable || view_.grossG <= 0) {
    note(T::err_weight_unstable);
    return;
  }
  waiting_ = Waiting::create;
  show(Screen::empty_weight);
}

void Flow::book() {
  if (!view_.spool) return;
  if (!view_.stable || view_.grossG <= 0) {
    note(T::err_weight_unstable);
    return;
  }

  view_.busy = true;
  changed();
  auto r = backend_.weigh(view_.spool->id, view_.grossG, 0);
  view_.busy = false;

  if (!r && r.problem.code == "station/EMPTY_WEIGHT_UNKNOWN") {
    waiting_ = Waiting::book;
    show(Screen::empty_weight);
    return;
  }
  if (!r) {
    fail(r.problem);
    return;
  }

  view_.spool = *r.value;
  view_.bookedG = r.value->remainingG;
  note(T::spool_booked, formatGrams(r.value->remainingG));
}

bool Flow::saveEmptySpool(const std::string& label) {
  std::string name = label;
  while (!name.empty() && name.back() == ' ') name.pop_back();
  while (!name.empty() && name.front() == ' ') name.erase(name.begin());
  if (name.empty()) {
    say(T::empty_save_name, "", true);
    return false;
  }
  if (!view_.stable) {
    say(T::err_weight_unstable, "", true);
    return false;
  }
  const float grams = std::round(view_.grossG);
  if (grams < kMinEmptyG || grams > kMaxEmptyG) {
    say(T::empty_save_range, "", true);
    return false;
  }
  view_.busy = true;
  changed();
  auto r = backend_.saveEmptyWeight(name, grams);
  if (!r) {
    fail(r.problem);
    return false;
  }
  view_.busy = false;
  view_.emptyWeights = *r.value;
  say(T::empty_saved, name + ", " + formatGrams(grams) + " g", false);
  return true;
}

void Flow::pickEmptyWeight(float grams) {
  if (grams <= 0 || waiting_ == Waiting::nothing) return;
  const Waiting w = waiting_;
  waiting_ = Waiting::nothing;

  view_.busy = true;
  changed();

  Result<SpoolView> r = w == Waiting::book ? backend_.weigh(view_.spool->id, view_.grossG, grams)
                                           : backend_.createSpool(view_.material->uuid, view_.grossG, grams);
  view_.busy = false;
  if (!r) {
    fail(r.problem);
    show(view_.spool ? Screen::spool : Screen::spools);
    return;
  }

  openSpool(*r.value);
  view_.bookedG = r.value->remainingG;
  note(T::spool_booked, formatGrams(r.value->remainingG));
}

void Flow::writeTag() {
  if (!view_.spool) return;
  if (!view_.tagPresent || tagMemory_.empty()) {
    note(T::spool_place_tag);
    return;
  }

  show(Screen::writing);
  view_.busy = true;
  view_.writeBlock = -1;
  changed();

  auto planned = backend_.plan(view_.tagUid, view_.spool->id, tagMemory_);
  if (!planned) {
    fail(planned.problem);
    show(Screen::spool);
    return;
  }

  const Plan& p = *planned.value;
  view_.writeBlocks = static_cast<int>(p.changed.size());
  bool written = true;

  for (std::size_t i = 0; i < p.changed.size() && written; ++i) {
    const int block = p.changed[i];
    view_.writeBlock = static_cast<int>(i) + 1;
    changed();
    const std::size_t at = static_cast<std::size_t>(block) * static_cast<std::size_t>(p.blockSize);
    if (at + static_cast<std::size_t>(p.blockSize) > p.image.size()) {
      written = false;
      break;
    }
    // A write can fail on a weak field: try each block three times.
    bool ok = false;
    for (int attempt = 0; attempt < 3 && !ok; ++attempt) ok = tags_.writeBlock(block, &p.image[at], p.blockSize);
    written = ok;
  }

  std::vector<std::uint8_t> back;
  if (written && !tags_.readMemory(back)) written = false;

  view_.busy = false;
  view_.writeBlock = -1;

  if (!written) {
    view_.message = Message{T::err_nfc_write, "", true};
    show(Screen::spool);
    return;
  }

  auto confirmed = backend_.confirm(view_.tagUid, p.token, back);
  if (!confirmed) {
    fail(confirmed.problem);
    show(Screen::spool);
    return;
  }

  tagMemory_ = back;
  view_.tagRead = true;
  view_.tagFormat = confirmed.value->format;
  view_.tagMatch = confirmed.value->match;
  if (confirmed.value->spool) view_.spool = *confirmed.value->spool;
  note(T::write_done);
  show(Screen::spool);
}

void Flow::chooseSlot() {
  if (!view_.spool) return;
  view_.busy = true;
  show(Screen::slots);
  auto r = backend_.printers();
  view_.busy = false;
  if (!r) {
    fail(r.problem);
    show(Screen::spool);
    return;
  }
  view_.printers = *r.value;
  changed();
}

void Flow::pickSlot(std::size_t printer, std::size_t tool) {
  if (!view_.spool || printer >= view_.printers.size() || tool >= view_.printers[printer].tools.size()) return;

  const auto& p = view_.printers[printer];
  view_.busy = true;
  changed();
  auto r = backend_.assign(view_.spool->id, p.id, p.tools[tool].id);
  view_.busy = false;
  if (!r) {
    fail(r.problem);
    return;
  }
  view_.spool = *r.value;
  show(Screen::spool);
}

void Flow::takeOut() {
  if (!view_.spool || view_.spool->toolPrinter.empty()) return;
  view_.busy = true;
  changed();
  auto r = backend_.unassign(view_.spool->id, view_.spool->toolPrinter, view_.spool->tool);
  view_.busy = false;
  if (!r) {
    fail(r.problem);
    return;
  }
  view_.spool = *r.value;
  show(Screen::spool);
}

}  // namespace pss
