#include <algorithm>
// Native tests of the station's logic: no hardware, no network.
#include <unity.h>

#include <cctype>
#include <map>

#include "core/codec.hpp"
#include "core/flow.hpp"
#include "core/i18n.hpp"
#include "core/model.hpp"
#include "core/ota.hpp"
#include "core/scale_filter.hpp"
#include "core/skin.hpp"
#include "core/tls.hpp"

using namespace pss;

void setUp() {}
void tearDown() {}

// ---- codec ----

void test_base64_round_trip() {
  for (std::size_t n = 0; n < 10; ++n) {
    std::vector<std::uint8_t> in;
    for (std::size_t i = 0; i < n; ++i) in.push_back(static_cast<std::uint8_t>(i * 37 + 1));
    std::vector<std::uint8_t> out;
    TEST_ASSERT_TRUE(base64Decode(base64Encode(in), out));
    TEST_ASSERT_TRUE(in == out);
  }
  TEST_ASSERT_EQUAL_STRING("4UAoAQ==", base64Encode({0xE1, 0x40, 0x28, 0x01}).c_str());
  std::vector<std::uint8_t> out;
  TEST_ASSERT_FALSE(base64Decode("abc", out));
  TEST_ASSERT_FALSE(base64Decode("a=bc", out));
  TEST_ASSERT_FALSE(base64Decode("ab!c", out));
}

void test_uid_and_station_id() {
  const std::uint8_t lsb[8] = {0x78, 0x56, 0x34, 0x12, 0x08, 0x01, 0x04, 0xE0};
  TEST_ASSERT_EQUAL_STRING("E004010812345678", uidHex(lsb).c_str());
  const std::uint8_t mac[6] = {0x3F, 0x9A, 0x0C, 0x11, 0xD2, 0xE4};
  TEST_ASSERT_EQUAL_STRING("st_3f9a0c11d2e4", stationId(mac).c_str());
}

void test_user_blocks() {
  // UID E0 04 01 08 ... read LSB first: an NXP ICODE SLIX2 with its counter block.
  const std::uint8_t slix2[8] = {0xAA, 0xAA, 0xAA, 0xAA, 0x08, 0x01, 0x04, 0xE0};
  TEST_ASSERT_EQUAL(79, userBlocks(slix2, 80, 4));
  TEST_ASSERT_EQUAL(28, userBlocks(slix2, 28, 4));  // ICODE SLIX: no counter
  const std::uint8_t st[8] = {0xAA, 0xAA, 0xAA, 0xAA, 0x08, 0x01, 0x02, 0xE0};  // STMicroelectronics
  TEST_ASSERT_EQUAL(80, userBlocks(st, 80, 4));
}

void test_http_date() {
  std::int64_t t = 0;
  TEST_ASSERT_TRUE(parseHttpDate("Sun, 13 Dec 2026 21:34:05 GMT", t));
  TEST_ASSERT_EQUAL_INT64(1797197645LL, t);
  TEST_ASSERT_TRUE(parseHttpDate("Thu, 01 Jan 1970 00:00:00 GMT", t));
  TEST_ASSERT_EQUAL_INT64(0, t);
  TEST_ASSERT_TRUE(parseHttpDate("Tue, 29 Feb 2028 12:00:00 GMT", t));
  TEST_ASSERT_EQUAL_INT64(1835438400LL, t);
  TEST_ASSERT_FALSE(parseHttpDate("Sun, 13 Dec 2026 21:34:05 CET", t));
  TEST_ASSERT_FALSE(parseHttpDate("13 Dec 2026", t));
  TEST_ASSERT_FALSE(parseHttpDate("Sun, 13 Foo 2026 21:34:05 GMT", t));
}

void test_format_grams() {
  TEST_ASSERT_EQUAL_STRING("819.4", formatGrams(819.43F).c_str());
  TEST_ASSERT_EQUAL_STRING("1000", formatGrams(999.98F).c_str());
  TEST_ASSERT_EQUAL_STRING("0", formatGrams(0.02F).c_str());
}

// ---- i18n ----

void test_every_text_in_both_languages() {
  auto en = Catalog::builtin("en");
  auto de = Catalog::builtin("de");
  for (int i = 0; i < static_cast<int>(T::count_); ++i) {
    const T k = static_cast<T>(i);
    TEST_ASSERT_TRUE(std::string(en->tr(k)).size() > 0);
    TEST_ASSERT_TRUE(samePlaceholders(de->tr(k), en->tr(k)));
    TEST_ASSERT_EQUAL(k, keyOf(keyName(k)));
  }
  TEST_ASSERT_EQUAL_STRING("Spulenwaage", de->tr(T::home_title));
  TEST_ASSERT_EQUAL_STRING("en", Catalog::builtin("fr")->code().c_str());
  TEST_ASSERT_EQUAL(T::count_, keyOf("no_such_key"));
  TEST_ASSERT_EQUAL(T::err_materials_missing, errorKey("station/MATERIALS_UNAVAILABLE"));
  TEST_ASSERT_EQUAL(T::err_unauthorized, errorKey("http/401"));
}

void test_language_file() {
  std::string why;
  auto fr = Catalog::fromJson(R"({"format":"pss-lang/1","code":"fr","name":"Français","texts":{
    "home_title":"Balance à bobines",
    "spool_remaining":"%s g restants",
    "spool_in_tool":"Dans %s",
    "spool_booked":"%d g",
    "ok":"D'accord 100 %%",
    "no_such_key":"x"}})", &why);
  TEST_ASSERT_NOT_NULL(fr.get());
  TEST_ASSERT_EQUAL_STRING("fr", fr->code().c_str());
  TEST_ASSERT_EQUAL_STRING("Balance à bobines", fr->tr(T::home_title));
  TEST_ASSERT_EQUAL_STRING("%s g restants", fr->tr(T::spool_remaining));
  TEST_ASSERT_EQUAL_STRING("D'accord 100 %", fr->tr(T::ok));
  // Wrong placeholders stay English; so does what the file leaves out.
  TEST_ASSERT_EQUAL_STRING("In %s, %s", fr->tr(T::spool_in_tool));
  TEST_ASSERT_EQUAL_STRING("Saved: %s g left", fr->tr(T::spool_booked));
  TEST_ASSERT_EQUAL_STRING("Cancel", fr->tr(T::cancel));
  TEST_ASSERT_EQUAL(3, static_cast<int>(fr->translated()));
  TEST_ASSERT_EQUAL(3, static_cast<int>(fr->skipped()));

  // A German file lies over the built-in German.
  auto de = Catalog::fromJson(R"({"format":"pss-lang/1","code":"de","texts":{"home_title":"Waage"}})");
  TEST_ASSERT_EQUAL_STRING("Waage", de->tr(T::home_title));
  TEST_ASSERT_EQUAL_STRING("Abbrechen", de->tr(T::cancel));

  TEST_ASSERT_NULL(Catalog::fromJson(R"({"format":"pss-lang/2","code":"fr","texts":{}})", &why).get());
  TEST_ASSERT_NULL(Catalog::fromJson(R"({"format":"pss-lang/1","code":"FR","texts":{}})", &why).get());
  TEST_ASSERT_NULL(Catalog::fromJson("[", &why).get());
  TEST_ASSERT_TRUE(validLangCode("pt-br"));
  TEST_ASSERT_FALSE(validLangCode("p"));
  TEST_ASSERT_FALSE(validLangCode("de_DE"));
  TEST_ASSERT_FALSE(samePlaceholders("%n", ""));
  TEST_ASSERT_FALSE(samePlaceholders("%s %s", "%s"));
}

void test_skins() {
  TEST_ASSERT_EQUAL_STRING("prusa_pro", builtinSkins().front().id.c_str());
  TEST_ASSERT_EQUAL(4, static_cast<int>(builtinSkins().size()));
  TEST_ASSERT_EQUAL_HEX32(0xED3023, builtinSkin("voron_red").accent);
  TEST_ASSERT_EQUAL_HEX32(0xF0504A, builtinSkin("voron_red").accentText);
  TEST_ASSERT_EQUAL_STRING("prusa_pro", builtinSkin("nope").id.c_str());

  Skin s;
  TEST_ASSERT_TRUE(parseSkin(R"({"format":"pss-skin/1","id":"ocean","name":"Ocean",
    "colors":{"accent":"#1E88E5","background":"#0B1520"}})", s));
  TEST_ASSERT_EQUAL_STRING("Ocean", s.name.c_str());
  TEST_ASSERT_EQUAL_HEX32(0x1E88E5, s.accent);
  TEST_ASSERT_EQUAL_HEX32(0x1E88E5, s.accentText);  // follows the accent when not given
  TEST_ASSERT_EQUAL_HEX32(builtinSkins().front().text, s.text);
  std::string why;
  TEST_ASSERT_FALSE(parseSkin(R"({"format":"pss-skin/1","id":"x","colors":{"accent":"red"}})", s, &why));
  TEST_ASSERT_FALSE(parseSkin(R"({"format":"pss-skin/1","id":"X Y","colors":{}})", s, &why));
}

// ---- scale ----

void test_weight_filter_tare_calibrate_steady() {
  WeightFilter f(Calibration{1000, 100.0F});
  std::uint32_t t = 0;
  for (int i = 0; i < 9; ++i) f.add(1000 + 100 * 500, t += 100);  // 500 g
  TEST_ASSERT_EQUAL_FLOAT(500.0F, f.grams());
  TEST_ASSERT_FALSE(f.steady());  // not yet long enough

  for (int i = 0; i < 12; ++i) f.add(1000 + 100 * 500 + (i % 2 ? 20 : -20), t += 100);  // ±0.2 g noise
  TEST_ASSERT_TRUE(f.steady());

  f.add(1000 + 100 * 9000, t += 100);  // one spike does not move the median
  TEST_ASSERT_FLOAT_WITHIN(0.3F, 500.0F, f.grams());

  f.tare();
  for (int i = 0; i < 9; ++i) f.add(1000 + 100 * 500, t += 100);
  TEST_ASSERT_EQUAL_FLOAT(0.0F, f.grams());

  // Calibrate with 1000 g placed: counts grow by 200000, so 200 counts per gram.
  for (int i = 0; i < 9; ++i) f.add(1000 + 100 * 500 + 200000, t += 100);
  TEST_ASSERT_TRUE(f.calibrate(1000.0F));
  for (int i = 0; i < 9; ++i) f.add(1000 + 100 * 500 + 100000, t += 100);
  TEST_ASSERT_EQUAL_FLOAT(500.0F, f.grams());
  TEST_ASSERT_FALSE(f.calibrate(10.0F));
}

void test_weight_filter_holds_the_shown_gram() {
  WeightFilter f(Calibration{0, 100.0F});
  std::uint32_t t = 0;
  // Around zero, noise of up to 0.6 g reads as 0.
  for (int i = 0; i < 20; ++i) {
    f.add(i % 2 ? 60 : -30, t += 100);
    TEST_ASSERT_EQUAL_FLOAT(0.0F, f.grams());
  }
  // 250.4 g shows 250; noise of a few tenths around it does not move it.
  for (int i = 0; i < 9; ++i) f.add(25040, t += 100);
  TEST_ASSERT_EQUAL_FLOAT(250.0F, f.grams());
  for (int i = 0; i < 20; ++i) {
    f.add(i % 2 ? 25060 : 24990, t += 100);  // 249.9 ... 250.6 g
    TEST_ASSERT_EQUAL_FLOAT(250.0F, f.grams());
  }
  // A real change moves it.
  for (int i = 0; i < 9; ++i) f.add(25200, t += 100);
  TEST_ASSERT_EQUAL_FLOAT(252.0F, f.grams());
}

// ---- model ----

void test_parse_tag_and_plan() {
  TagView t;
  TEST_ASSERT_TRUE(parseTag(R"({"format":"openprinttag","uid":"E004010812345678","match":"link",
    "spool":{"id":7,"uuid":"u","material":"PLA Galaxy Black","brand":"Prusament","color":"#3D3E3DFF",
    "remaining_g":819.4,"empty_g":193,"tagged":true,"tool":{"printer":"mk1","tool":"slot-2"}},
    "material":{"name":"PLA Galaxy Black","brand":"Prusament"}})",
                            t));
  TEST_ASSERT_TRUE(t.spool.has_value());
  TEST_ASSERT_EQUAL(7, t.spool->id);
  TEST_ASSERT_EQUAL_STRING("slot-2", t.spool->tool.c_str());
  TEST_ASSERT_EQUAL_FLOAT(819.4F, t.spool->remainingG);

  Plan p;
  TEST_ASSERT_TRUE(parsePlan(R"({"token":"pl_1","image":"4UAoAQAAAAA=","block_size":4,"changed":[0,1]})", p));
  TEST_ASSERT_EQUAL(8, static_cast<int>(p.image.size()));
  TEST_ASSERT_EQUAL(2, static_cast<int>(p.changed.size()));

  Problem pr = parseProblem(409, R"({"code":"station/TAG_VERIFY_FAILED","title":"x","params":{"block":25}})");
  TEST_ASSERT_EQUAL_STRING("station/TAG_VERIFY_FAILED", pr.code.c_str());
  TEST_ASSERT_EQUAL(25, pr.block);
  TEST_ASSERT_EQUAL_STRING("http/502", parseProblem(502, "<html>").code.c_str());
}

void test_bodies() {
  TEST_ASSERT_EQUAL_STRING(R"({"station":"st_1","gross_g":12.5,"stable":true,"tag":null,"screen":"home"})",
                           stateBody("st_1", 12.5F, true, "", "home", 0).c_str());
  TEST_ASSERT_EQUAL_STRING("PLA%20Galaxy%2BBlack", urlEncode("PLA Galaxy+Black").c_str());

  std::optional<Selection> sel;
  std::optional<Prefs> prefs;
  TEST_ASSERT_TRUE(parseState(R"({"selection":null,"prefs":{"lang":"fr","lang_rev":"ab12","skin":"voron_red","skin_rev":""}})",
                              sel, prefs));
  TEST_ASSERT_FALSE(sel.has_value());
  TEST_ASSERT_TRUE(prefs.has_value());
  TEST_ASSERT_EQUAL_STRING("ab12", prefs->langRev.c_str());
  TEST_ASSERT_EQUAL_STRING("voron_red", prefs->skin.c_str());

  Assets a;
  TEST_ASSERT_TRUE(parseAssets(R"({"languages":[{"code":"en","name":"English"}],"skins":[{"id":"mint","name":"Mint"}]})", a));
  TEST_ASSERT_EQUAL_STRING("Mint", a.skins[0].name.c_str());
  TEST_ASSERT_EQUAL_STRING(R"({"station":"st_1","lang":"fr"})", prefsBody("st_1", "fr", "").c_str());
}

// ---- flow ----

struct FakeBackend : Backend {
  std::map<std::int64_t, SpoolView> spoolsById;
  bool emptyKnown = true;
  bool offline = false;
  bool untrusted = false;
  std::string unreachable;  // hello fails as "net" with this reason
  std::string pairing;  // "" paired, else the problem code hello and state answer
  bool newCode = false;
  Problem assignRefused;  // a code here: assign fails with it
  std::optional<Selection> selection;
  std::optional<Prefs> prefs;
  std::optional<FirmwareOffer> firmware;
  std::vector<std::string> results;  // "0.2.2 ok reason"
  Prefs held{"de", "", "prusa_pro", ""};
  std::map<std::string, std::string> files;  // "lang/fr" -> file
  std::vector<std::string> calls;
  std::vector<std::uint8_t> confirmed;
  int states = 0;

  Problem net() { return Problem{"net", "", 0, -1}; }

  Result<Hello> hello(const std::string& lang, const std::string& skin, bool changed) override {
    calls.push_back("hello");
    if (offline) return Result<Hello>::fail(net());
    if (untrusted) return Result<Hello>::fail(Problem{"tls", "AB:CD", 0, -1});
    if (!unreachable.empty()) return Result<Hello>::fail(Problem{"net", unreachable, 0, -1});
    if (!pairing.empty()) return Result<Hello>::fail(Problem{pairing, "", 403, -1, newCode});
    if (changed) {
      held.lang = lang;
      held.langRev = files.count("lang/" + lang) ? "r1" : "";
      held.skin = skin;
    }
    return Result<Hello>::ok(Hello{"Scale", held, {{"Prusament", 193}}});
  }
  Result<StateAnswer> state(float, bool, const std::string&, const std::string&, std::int64_t) override {
    ++states;
    if (offline) return Result<StateAnswer>::fail(net());
    if (!pairing.empty()) return Result<StateAnswer>::fail(Problem{pairing, "", 403, -1});
    StateAnswer a{selection, prefs, firmware};
    selection.reset();
    return Result<StateAnswer>::ok(a);
  }
  Result<Assets> assets() override {
    if (offline) return Result<Assets>::fail(net());
    return Result<Assets>::ok(Assets{{{"en", "English"}, {"de", "Deutsch"}, {"fr", "Français"}},
                                     {{"prusa_pro", "Prusa Pro"}, {"ocean", "Ocean"}}});
  }
  Result<Prefs> setPrefs(const std::string& lang, const std::string& skin) override {
    calls.push_back("prefs:" + lang + ":" + skin);
    if (offline) return Result<Prefs>::fail(net());
    if (!lang.empty()) {
      held.lang = lang;
      held.langRev = files.count("lang/" + lang) ? "r1" : "";
    }
    if (!skin.empty()) {
      held.skin = skin;
      held.skinRev = files.count("skin/" + skin) ? "s1" : "";
    }
    return Result<Prefs>::ok(held);
  }
  Result<std::string> languageFile(const std::string& code) override {
    calls.push_back("file:lang/" + code);
    if (!files.count("lang/" + code)) return Result<std::string>::fail(Problem{"http/404", "", 404, -1});
    return Result<std::string>::ok(files["lang/" + code]);
  }
  Result<std::string> skinFile(const std::string& id) override {
    calls.push_back("file:skin/" + id);
    if (!files.count("skin/" + id)) return Result<std::string>::fail(Problem{"http/404", "", 404, -1});
    return Result<std::string>::ok(files["skin/" + id]);
  }
  Result<TagView> readTag(const std::string& uid, const std::vector<std::uint8_t>&) override {
    calls.push_back("read");
    TagView t;
    t.uid = uid;
    if (uid == "E0040108AAAAAAAA") {
      t.format = "openprinttag";
      t.match = "link";
      t.spool = spoolsById[7];
    } else {
      t.format = "blank";
      t.match = "none";
    }
    return Result<TagView>::ok(t);
  }
  Result<Page> materials(const std::string& q, int offset, bool) override {
    calls.push_back("materials:" + q + ":" + std::to_string(offset));
    Page p;
    p.materials.push_back({"m1", "PLA Galaxy Black", "Prusament", "PLA", "#3D3E3DFF", 1});
    p.next = offset == 0 ? 20 : -1;
    return Result<Page>::ok(p);
  }
  Result<Page> spools(const std::string&, int) override {
    Page p;
    p.spools.push_back(spoolsById[7]);
    return Result<Page>::ok(p);
  }
  Result<SpoolView> spool(std::int64_t id) override {
    if (!spoolsById.count(id)) return Result<SpoolView>::fail(Problem{"station/UNKNOWN_SPOOL", "", 404, -1});
    return Result<SpoolView>::ok(spoolsById[id]);
  }
  Result<std::vector<PrinterRow>> printers() override {
    return Result<std::vector<PrinterRow>>::ok({PrinterRow{"mk1", "Printer A", "idle", {{"slot-1", "Slot 1", "slot", 0, ""}}}});
  }
  Result<SpoolView> weigh(std::int64_t id, float gross, float empty) override {
    calls.push_back("weigh");
    auto& s = spoolsById[id];
    if (empty <= 0 && !emptyKnown) return Result<SpoolView>::fail(Problem{"station/EMPTY_WEIGHT_UNKNOWN", "", 409, -1});
    if (empty > 0) s.emptyG = empty;
    s.remainingG = gross - s.emptyG;
    return Result<SpoolView>::ok(s);
  }
  Result<SpoolView> createSpool(const std::string& material, float gross, float empty) override {
    SpoolView s;
    s.id = 100;
    s.materialUuid = material;
    s.emptyG = empty;
    s.remainingG = gross - empty;
    spoolsById[100] = s;
    return Result<SpoolView>::ok(s);
  }
  std::vector<EmptyWeight> savedEmpty;
  Result<bool> firmwareResult(const std::string& version, bool ok, const std::string& reason) override {
    results.push_back(version + (ok ? " ok " : " failed ") + reason);
    return Result<bool>::ok(true);
  }
  Result<std::vector<EmptyWeight>> saveEmptyWeight(const std::string& label, float grams) override {
    calls.push_back("empty");
    savedEmpty.push_back({label, grams});
    return Result<std::vector<EmptyWeight>>::ok(savedEmpty);
  }
  Result<SpoolView> assign(std::int64_t id, const std::string& p, const std::string& t) override {
    if (!assignRefused.code.empty()) return Result<SpoolView>::fail(assignRefused);
    spoolsById[id].toolPrinter = p;
    spoolsById[id].tool = t;
    return Result<SpoolView>::ok(spoolsById[id]);
  }
  Result<SpoolView> unassign(std::int64_t id, const std::string&, const std::string&) override {
    spoolsById[id].toolPrinter.clear();
    spoolsById[id].tool.clear();
    return Result<SpoolView>::ok(spoolsById[id]);
  }
  Result<Plan> plan(const std::string&, std::int64_t, const std::vector<std::uint8_t>& mem) override {
    Plan p;
    p.token = "pl_1";
    p.image = mem;
    p.image[0] = 0xE1;
    p.image[5] = 0x42;
    p.changed = {0, 1};
    return Result<Plan>::ok(p);
  }
  Result<TagView> confirm(const std::string& uid, const std::string& token,
                          const std::vector<std::uint8_t>& mem) override {
    calls.push_back("confirm:" + token);
    confirmed = mem;
    TagView t;
    t.uid = uid;
    t.format = "openprinttag";
    t.match = "link";
    t.spool = spoolsById[7];
    t.spool->tagged = true;
    return Result<TagView>::ok(t);
  }
};

struct FakeTag : TagIo {
  std::vector<std::uint8_t> mem = std::vector<std::uint8_t>(16, 0);
  int failWrites = 0;
  int writes = 0;
  bool writeBlock(int block, const std::uint8_t* data, int len) override {
    ++writes;
    if (failWrites > 0) {
      --failWrites;
      return false;
    }
    for (int i = 0; i < len; ++i) mem[static_cast<std::size_t>(block * len + i)] = data[i];
    return true;
  }
  bool readMemory(std::vector<std::uint8_t>& out) override {
    out = mem;
    return true;
  }
};

struct MemCache : AssetCache {
  std::map<std::string, std::pair<std::string, std::string>> files;
  bool load(const std::string& kind, const std::string& id, std::string& rev, std::string& data) override {
    auto it = files.find(kind + "/" + id);
    if (it == files.end()) return false;
    rev = it->second.first;
    data = it->second.second;
    return true;
  }
  bool save(const std::string& kind, const std::string& id, const std::string& rev, const std::string& data) override {
    files[kind + "/" + id] = {rev, data};
    return true;
  }
  void remove(const std::string& kind, const std::string& id) override { files.erase(kind + "/" + id); }
};

MemCache noCache;

FakeBackend makeBackend() {
  FakeBackend b;
  SpoolView s;
  s.id = 7;
  s.material = "PLA Galaxy Black";
  s.brand = "Prusament";
  s.emptyG = 193;
  s.remainingG = 1000;
  b.spoolsById[7] = s;
  return b;
}

void test_known_tag_opens_its_spool_and_books() {
  FakeBackend b = makeBackend();
  FakeTag tag;
  Flow f(b, tag, noCache);
  TEST_ASSERT_TRUE(f.connect());
  TEST_ASSERT_EQUAL_STRING("de", f.view().texts->code().c_str());

  f.tagArrived("E0040108AAAAAAAA", tag.mem);
  TEST_ASSERT_EQUAL(Screen::spool, f.view().screen);
  TEST_ASSERT_EQUAL(7, f.view().spool->id);

  f.book();  // not steady yet
  TEST_ASSERT_EQUAL(T::err_weight_unstable, f.view().message.key);

  f.tick(1000, 1012.4F, true);
  f.book();
  TEST_ASSERT_FLOAT_WITHIN(0.01F, 819.4F, f.view().bookedG);
  TEST_ASSERT_EQUAL(T::spool_booked, f.view().message.key);
}

void test_auto_book_books_once_and_taking_off_goes_home() {
  FakeBackend b = makeBackend();
  FakeTag tag;
  Flow f(b, tag, noCache);
  f.setAutoBook(true);
  f.tagArrived("E0040108AAAAAAAA", tag.mem);
  TEST_ASSERT_EQUAL(Screen::spool, f.view().screen);

  auto weighs = [&] { return std::count(b.calls.begin(), b.calls.end(), std::string("weigh")); };
  f.tick(1000, 1012.0F, false);  // not still yet: nothing booked
  TEST_ASSERT_EQUAL(0, weighs());
  f.tick(2000, 1012.0F, true);
  TEST_ASSERT_EQUAL(1, weighs());
  TEST_ASSERT_EQUAL(T::spool_booked, f.view().message.key);
  f.tick(3000, 1013.0F, true);  // a gram of noise: not again
  TEST_ASSERT_EQUAL(1, weighs());
  f.tick(4000, 1005.0F, true);  // it moved: again
  TEST_ASSERT_EQUAL(2, weighs());

  f.tick(5000, 3.0F, false);  // taken off
  TEST_ASSERT_EQUAL(Screen::home, f.view().screen);
  TEST_ASSERT_FALSE(f.view().spool.has_value());
}

void test_without_auto_book_nothing_is_booked_but_taking_off_goes_home() {
  FakeBackend b = makeBackend();
  FakeTag tag;
  Flow f(b, tag, noCache);
  f.tagArrived("E0040108AAAAAAAA", tag.mem);
  f.tick(1000, 900.0F, true);
  TEST_ASSERT_EQUAL(0, std::count(b.calls.begin(), b.calls.end(), std::string("weigh")));
  f.tick(2000, 0.0F, true);
  TEST_ASSERT_EQUAL(Screen::home, f.view().screen);
}

void test_tag_taken_away_closes_the_spool_after_a_while() {
  FakeBackend b = makeBackend();
  FakeTag tag;
  Flow f(b, tag, noCache);
  f.tagArrived("E0040108AAAAAAAA", tag.mem);
  f.tick(1000, 0.0F, true);
  f.tagLeft();
  f.tick(2000, 0.0F, true);
  f.tick(2000 + Flow::kTagGoneMs - 100, 0.0F, true);
  TEST_ASSERT_EQUAL(Screen::spool, f.view().screen);  // not yet
  f.tick(2000 + Flow::kTagGoneMs + 100, 0.0F, true);
  TEST_ASSERT_EQUAL(Screen::home, f.view().screen);
  TEST_ASSERT_FALSE(f.view().spool.has_value());
}

void test_tag_back_or_spool_on_the_scale_keeps_the_spool() {
  FakeBackend b = makeBackend();
  FakeTag tag;
  Flow f(b, tag, noCache);
  f.tagArrived("E0040108AAAAAAAA", tag.mem);
  f.tick(1000, 0.0F, true);
  f.tagLeft();
  f.tick(2000, 0.0F, true);
  f.tagArrived("E0040108AAAAAAAA", tag.mem);  // back in time
  f.tick(2000 + Flow::kTagGoneMs + 100, 0.0F, true);
  TEST_ASSERT_EQUAL(Screen::spool, f.view().screen);

  f.tagLeft();
  f.tick(40000, 1012.0F, true);  // the spool still lies on the scale
  f.tick(40000 + Flow::kTagGoneMs + 100, 1012.0F, true);
  TEST_ASSERT_EQUAL(Screen::spool, f.view().screen);
}

void test_new_spool_from_the_start_screen() {
  FakeBackend b = makeBackend();
  FakeTag tag;
  Flow f(b, tag, noCache);
  f.tick(1000, 1100.0F, true);
  f.createSpool();
  TEST_ASSERT_EQUAL(Screen::materials, f.view().screen);
  f.pickMaterial(0);
  // Straight on to the empty weight of the new spool, not the spool list.
  TEST_ASSERT_EQUAL(Screen::empty_weight, f.view().screen);

  // Not still: the list stays with the hint, and choosing later is normal.
  f.home();
  f.tick(2000, 1100.0F, false);
  f.createSpool();
  f.pickMaterial(0);
  TEST_ASSERT_EQUAL(Screen::spools, f.view().screen);
  TEST_ASSERT_EQUAL(T::err_weight_unstable, f.view().message.key);
  f.chooseSpool();
  f.pickMaterial(0);
  TEST_ASSERT_EQUAL(Screen::spools, f.view().screen);
}

void test_unknown_empty_weight_is_asked_once() {
  FakeBackend b = makeBackend();
  b.emptyKnown = false;
  FakeTag tag;
  Flow f(b, tag, noCache);
  f.tagArrived("E0040108AAAAAAAA", tag.mem);
  f.tick(1000, 700.0F, true);
  f.book();
  TEST_ASSERT_EQUAL(Screen::empty_weight, f.view().screen);
  f.pickEmptyWeight(230.0F);
  TEST_ASSERT_EQUAL(Screen::spool, f.view().screen);
  TEST_ASSERT_FLOAT_WITHIN(0.01F, 470.0F, f.view().bookedG);
}

void test_choose_spool_then_write_a_blank_tag() {
  FakeBackend b = makeBackend();
  FakeTag tag;
  tag.failWrites = 2;  // the first block needs three tries
  Flow f(b, tag, noCache);

  f.tagArrived("E004010812345678", tag.mem);
  TEST_ASSERT_EQUAL_STRING("blank", f.view().tagFormat.c_str());
  TEST_ASSERT_FALSE(f.view().spool.has_value());

  f.chooseSpool();
  TEST_ASSERT_EQUAL(Screen::materials, f.view().screen);
  TEST_ASSERT_EQUAL(20, f.view().materialsNext);
  f.moreMaterials();
  TEST_ASSERT_EQUAL(2, static_cast<int>(f.view().materials.size()));
  f.pickMaterial(0);
  TEST_ASSERT_EQUAL(Screen::spools, f.view().screen);
  f.pickSpool(0);
  TEST_ASSERT_EQUAL(Screen::spool, f.view().screen);

  f.writeTag();
  TEST_ASSERT_EQUAL(Screen::spool, f.view().screen);
  TEST_ASSERT_EQUAL(T::write_done, f.view().message.key);
  TEST_ASSERT_EQUAL(0xE1, tag.mem[0]);
  TEST_ASSERT_EQUAL(0x42, tag.mem[5]);
  TEST_ASSERT_EQUAL(4, tag.writes);
  TEST_ASSERT_TRUE(b.confirmed == tag.mem);
  TEST_ASSERT_TRUE(f.view().spool->tagged);
}

void test_write_gives_up_after_three_tries() {
  FakeBackend b = makeBackend();
  FakeTag tag;
  tag.failWrites = 3;
  Flow f(b, tag, noCache);
  f.tagArrived("E004010812345678", tag.mem);
  f.chooseSpool();
  f.pickMaterial(0);
  f.pickSpool(0);
  f.writeTag();
  TEST_ASSERT_EQUAL(T::err_nfc_write, f.view().message.key);
  TEST_ASSERT_TRUE(f.view().message.error);
  TEST_ASSERT_TRUE(b.confirmed.empty());
}

// ---- tls ----

void test_fingerprint_forms() {
  const std::string hex = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
  TEST_ASSERT_EQUAL_STRING(hex.c_str(), normalizeFingerprint(hex).c_str());
  std::string colons;
  for (std::size_t i = 0; i < hex.size(); i += 2) colons += (i ? ":" : "") + hex.substr(i, 2);
  for (char& c : colons) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
  TEST_ASSERT_EQUAL_STRING(hex.c_str(), normalizeFingerprint(colons).c_str());
  TEST_ASSERT_EQUAL_STRING("", normalizeFingerprint(hex.substr(2)).c_str());
  TEST_ASSERT_EQUAL_STRING("", normalizeFingerprint(hex + "00").c_str());
  TEST_ASSERT_EQUAL_STRING("", normalizeFingerprint("g" + hex.substr(1)).c_str());
  TEST_ASSERT_EQUAL_STRING("", normalizeFingerprint("").c_str());

  std::uint8_t bytes[32];
  for (int i = 0; i < 32; ++i) bytes[i] = static_cast<std::uint8_t>(i % 2 ? 0xEF : 0x01);
  const std::string shown = formatFingerprint(bytes);
  TEST_ASSERT_EQUAL(95, shown.size());
  TEST_ASSERT_EQUAL_STRING("01:EF:01", shown.substr(0, 8).c_str());
  TEST_ASSERT_TRUE(sameFingerprint(normalizeFingerprint(shown), bytes));
  bytes[31] ^= 1;
  TEST_ASSERT_FALSE(sameFingerprint(normalizeFingerprint(shown), bytes));
  TEST_ASSERT_FALSE(sameFingerprint("", bytes));
}

void test_ca_pem() {
  TEST_ASSERT_TRUE(validCaPem("-----BEGIN CERTIFICATE-----\nMIIB\n-----END CERTIFICATE-----\n"));
  TEST_ASSERT_FALSE(validCaPem("MIIB"));
  TEST_ASSERT_FALSE(validCaPem("-----END CERTIFICATE----- -----BEGIN CERTIFICATE-----"));
  TEST_ASSERT_FALSE(validCaPem("-----BEGIN CERTIFICATE-----" + std::string(kMaxCaPem, 'A') + "-----END CERTIFICATE-----"));
}

// The setup keeps the stored token only for the server it was entered for.
void test_a_new_server_needs_a_new_token() {
  const std::string fp(64, 'a');
  const std::string other(64, 'b');
  const std::string ca = "-----BEGIN CERTIFICATE-----";
  const std::string at = "https://connect.example";
  const TlsTrust none;
  const TlsTrust pinned{fp, "", false};
  const TlsTrust signedBy{"", ca, false};
  const TlsTrust unchecked{"", "", true};

  // First setup, and nothing changed.
  TEST_ASSERT_FALSE(needsNewToken("", none, at, none));
  TEST_ASSERT_FALSE(needsNewToken(at, pinned, at, pinned));
  TEST_ASSERT_FALSE(needsNewToken(at, pinned, "https://connect.example:443", pinned));
  TEST_ASSERT_FALSE(needsNewToken(at, unchecked, at, unchecked));

  // Another scheme, host or port.
  TEST_ASSERT_TRUE(needsNewToken(at, pinned, "http://connect.example", pinned));
  TEST_ASSERT_TRUE(needsNewToken(at, pinned, "https://other.example", pinned));
  TEST_ASSERT_TRUE(needsNewToken(at, pinned, "https://connect.example:8443", pinned));
  TEST_ASSERT_TRUE(needsNewToken("http://192.0.2.10:8080", none, "http://192.0.2.11:8080", none));
  TEST_ASSERT_TRUE(needsNewToken(at, pinned, "https://user@connect.example", pinned));

  // A weaker check of the certificate.
  TEST_ASSERT_TRUE(needsNewToken(at, pinned, at, TlsTrust{fp, "", true}));
  TEST_ASSERT_TRUE(needsNewToken(at, none, at, unchecked));
  TEST_ASSERT_TRUE(needsNewToken(at, pinned, at, none));
  TEST_ASSERT_TRUE(needsNewToken(at, signedBy, at, pinned));

  // A stricter one, or a new certificate of the same server.
  TEST_ASSERT_FALSE(needsNewToken(at, none, at, pinned));
  TEST_ASSERT_FALSE(needsNewToken(at, unchecked, at, signedBy));
  TEST_ASSERT_FALSE(needsNewToken(at, pinned, at, TlsTrust{other, "", false}));

  // On http:// the certificate settings mean nothing.
  TEST_ASSERT_FALSE(needsNewToken("http://192.0.2.10", pinned, "http://192.0.2.10", unchecked));
}

// S-19: a server that cannot be reached reads "no connection", not a TLS
// error; arduino-esp32 reports that as -1 ("Generic error").
void test_failure_detail() {
  const std::string at = "192.0.2.10:8443";
  // https, nothing listening: HTTPClient -1, ssl_client -1
  TEST_ASSERT_EQUAL_STRING("no connection to 192.0.2.10:8443",
                           failureDetail(at, -1, "connection refused", -1, "ERROR - Generic error").c_str());
  // pinned path: connect() failed before any HTTP
  TEST_ASSERT_EQUAL_STRING("no connection to 192.0.2.10:8443", failureDetail(at, 0, "", -1, "ERROR - Generic error").c_str());
  TEST_ASSERT_EQUAL_STRING("no connection to 192.0.2.10:8443", failureDetail(at, 0, "", 0, "").c_str());
  // http, nothing listening
  TEST_ASSERT_EQUAL_STRING("no connection to 192.0.2.10:8443", failureDetail(at, -1, "connection refused", 0, "").c_str());
  // a real TLS error is named
  TEST_ASSERT_EQUAL_STRING("192.0.2.10:8443, TLS X509 - Certificate verification failed",
                           failureDetail(at, -1, "connection refused", -0x2700,
                                         "X509 - Certificate verification failed").c_str());
  // connected, then no answer in time
  TEST_ASSERT_EQUAL_STRING("192.0.2.10:8443, read Timeout", failureDetail(at, -11, "read Timeout", 0, "").c_str());
}

void test_split_url() {
  Endpoint e;
  TEST_ASSERT_TRUE(splitUrl("https://connect.example/api/v1/x", e));
  TEST_ASSERT_TRUE(e.https);
  TEST_ASSERT_EQUAL_STRING("connect.example", e.host.c_str());
  TEST_ASSERT_EQUAL(443, e.port);
  TEST_ASSERT_TRUE(splitUrl("http://192.0.2.10:8080/api", e));
  TEST_ASSERT_FALSE(e.https);
  TEST_ASSERT_EQUAL_STRING("192.0.2.10", e.host.c_str());
  TEST_ASSERT_EQUAL(8080, e.port);
  TEST_ASSERT_TRUE(splitUrl("https://h:8443", e));
  TEST_ASSERT_EQUAL(8443, e.port);
  TEST_ASSERT_FALSE(splitUrl("ftp://h/", e));
  TEST_ASSERT_FALSE(splitUrl("https:///x", e));
  TEST_ASSERT_FALSE(splitUrl("https://h:0/", e));
  TEST_ASSERT_FALSE(splitUrl("https://h:70000/", e));
  TEST_ASSERT_FALSE(splitUrl("https://h:8a/", e));
  TEST_ASSERT_FALSE(splitUrl("https://[::1]:443/", e));
  TEST_ASSERT_FALSE(splitUrl("https://user@h/", e));
}

void test_untrusted_server_says_why_once() {
  FakeBackend b = makeBackend();
  b.untrusted = true;
  FakeTag tag;
  Flow f(b, tag, noCache);
  TEST_ASSERT_FALSE(f.connect());
  TEST_ASSERT_EQUAL(T::err_tls, f.view().message.key);
  TEST_ASSERT_EQUAL_STRING("AB:CD", f.view().message.detail.c_str());
  TEST_ASSERT_FALSE(f.view().online);
  f.dismissMessage();
  b.untrusted = false;
  TEST_ASSERT_TRUE(f.connect());
  TEST_ASSERT_EQUAL(T::count_, f.view().message.key);
}

void test_unreachable_server_says_where() {
  FakeBackend b = makeBackend();
  b.unreachable = "DNS connect.example";
  FakeTag tag;
  Flow f(b, tag, noCache);
  TEST_ASSERT_FALSE(f.connect());
  TEST_ASSERT_EQUAL(T::err_network, f.view().message.key);
  TEST_ASSERT_EQUAL_STRING("DNS connect.example", f.view().message.detail.c_str());
  f.dismissMessage();
  b.unreachable = "192.0.2.10:443, no connection";
  TEST_ASSERT_FALSE(f.connect());
  TEST_ASSERT_EQUAL_STRING("192.0.2.10:443, no connection", f.view().message.detail.c_str());
  b.unreachable.clear();
  TEST_ASSERT_TRUE(f.connect());
}

// ---- pairing ----

void test_key_and_code() {
  std::uint8_t random[32];
  for (int i = 0; i < 32; ++i) random[i] = static_cast<std::uint8_t>(i * 8 + 1);
  const std::string key = makeStationKey(random);
  TEST_ASSERT_EQUAL(64, key.size());
  TEST_ASSERT_EQUAL_STRING("0109", key.substr(0, 4).c_str());
  TEST_ASSERT_TRUE(validStationKey(key));
  TEST_ASSERT_FALSE(validStationKey(key.substr(1)));
  TEST_ASSERT_FALSE(validStationKey(std::string(64, 'A')));
  TEST_ASSERT_EQUAL_STRING("000042", makeCode(42).c_str());
  TEST_ASSERT_EQUAL_STRING("999999", makeCode(1999999).c_str());
  TEST_ASSERT_EQUAL_STRING("000000", makeCode(3000000).c_str());
}

void test_with_key() {
  const std::string body = withKey("{\"station\":\"st_1\"}", "ab", "123456");
  TEST_ASSERT_EQUAL_STRING("{\"station\":\"st_1\",\"key\":\"ab\",\"pair_code\":\"123456\"}", body.c_str());
  TEST_ASSERT_EQUAL_STRING("{\"key\":\"ab\"}", withKey("{\"key\":\"old\"}", "ab", "").c_str());
  TEST_ASSERT_EQUAL_STRING("", withKey("", "ab", "").c_str());
  TEST_ASSERT_EQUAL_STRING("[1]", withKey("[1]", "ab", "").c_str());
  const Problem p = parseProblem(403, "{\"code\":\"station/PAIRING_REQUIRED\",\"params\":{\"new_code\":true}}");
  TEST_ASSERT_EQUAL_STRING("station/PAIRING_REQUIRED", p.code.c_str());
  TEST_ASSERT_TRUE(p.newCode);
}

void test_pairing_screen_until_paired() {
  FakeBackend b = makeBackend();
  b.pairing = "station/PAIRING_REQUIRED";
  b.newCode = true;
  FakeTag tag;
  Flow f(b, tag, noCache);
  std::vector<std::pair<PairState, bool>> seen;
  f.onPairing = [&](PairState s, bool n) { seen.emplace_back(s, n); };

  TEST_ASSERT_FALSE(f.connect());
  TEST_ASSERT_EQUAL(Screen::pairing, f.view().screen);
  TEST_ASSERT_EQUAL(PairState::required, f.view().pairing);
  TEST_ASSERT_FALSE(f.view().online);
  TEST_ASSERT_EQUAL(T::count_, f.view().message.key);
  TEST_ASSERT_EQUAL(1, seen.size());
  TEST_ASSERT_TRUE(seen[0].first == PairState::required && seen[0].second);

  f.home();
  TEST_ASSERT_EQUAL(Screen::pairing, f.view().screen);

  b.pairing.clear();
  TEST_ASSERT_TRUE(f.connect());
  TEST_ASSERT_EQUAL(Screen::home, f.view().screen);
  TEST_ASSERT_EQUAL(PairState::paired, f.view().pairing);
  TEST_ASSERT_TRUE(seen.back().first == PairState::paired);
}

void test_refused_key_while_working() {
  FakeBackend b = makeBackend();
  FakeTag tag;
  Flow f(b, tag, noCache);
  TEST_ASSERT_TRUE(f.connect());
  b.pairing = "station/KEY_REFUSED";
  f.tick(1000, 100.0F, true);
  f.tick(2500, 200.0F, true);
  TEST_ASSERT_EQUAL(PairState::refused, f.view().pairing);
  TEST_ASSERT_EQUAL(Screen::pairing, f.view().screen);
  TEST_ASSERT_FALSE(f.view().online);
}

void test_new_spool_from_the_scale() {
  FakeBackend b = makeBackend();
  FakeTag tag;
  Flow f(b, tag, noCache);
  f.chooseSpool();
  f.pickMaterial(0);
  f.addSpoolFromScale();
  TEST_ASSERT_EQUAL(T::err_weight_unstable, f.view().message.key);
  f.tick(1000, 1180.0F, true);
  f.addSpoolFromScale();
  TEST_ASSERT_EQUAL(Screen::empty_weight, f.view().screen);
  f.pickEmptyWeight(193.0F);
  TEST_ASSERT_EQUAL(100, f.view().spool->id);
  TEST_ASSERT_FLOAT_WITHIN(0.01F, 987.0F, f.view().spool->remainingG);
}

void test_slot_and_take_out() {
  FakeBackend b = makeBackend();
  FakeTag tag;
  Flow f(b, tag, noCache);
  f.tagArrived("E0040108AAAAAAAA", tag.mem);
  f.chooseSlot();
  TEST_ASSERT_EQUAL(Screen::slots, f.view().screen);
  f.pickSlot(0, 0);
  TEST_ASSERT_EQUAL_STRING("slot-1", f.view().spool->tool.c_str());
  f.takeOut();
  TEST_ASSERT_TRUE(f.view().spool->tool.empty());
}

void test_a_refused_slot_says_why() {
  FakeBackend b = makeBackend();
  FakeTag tag;
  Flow f(b, tag, noCache);
  f.tagArrived("E0040108AAAAAAAA", tag.mem);
  f.chooseSlot();

  b.assignRefused = Problem{"station/TOOL_LOADED", "PLA", 409, -1};
  f.pickSlot(0, 0);
  TEST_ASSERT_EQUAL(T::err_tool_loaded, f.view().message.key);
  TEST_ASSERT_EQUAL_STRING("PLA", f.view().message.detail.c_str());

  b.assignRefused = Problem{"station/TOOL_LOADED", "", 409, -1};  // the material unknown
  f.pickSlot(0, 0);
  TEST_ASSERT_EQUAL(T::err_tool_loaded_other, f.view().message.key);

  b.assignRefused = Problem{"station/TOOL_PRINTING", "", 409, -1};
  f.pickSlot(0, 0);
  TEST_ASSERT_EQUAL(T::err_tool_printing, f.view().message.key);
  TEST_ASSERT_TRUE(f.view().message.error);
}

void test_an_empty_spool_is_saved_for_every_station() {
  FakeBackend b = makeBackend();
  FakeTag tag;
  Flow f(b, tag, noCache);

  f.tick(1000, 223.6F, false);
  TEST_ASSERT_FALSE(f.saveEmptySpool("eSun"));  // not still yet
  TEST_ASSERT_EQUAL(T::err_weight_unstable, f.view().message.key);

  f.tick(2000, 223.6F, true);
  TEST_ASSERT_FALSE(f.saveEmptySpool("   "));  // no name
  TEST_ASSERT_EQUAL(T::empty_save_name, f.view().message.key);

  TEST_ASSERT_TRUE(f.saveEmptySpool(" eSun 1 kg "));
  TEST_ASSERT_EQUAL_STRING("eSun 1 kg", b.savedEmpty.back().label.c_str());
  TEST_ASSERT_FLOAT_WITHIN(0.01F, 224.0F, b.savedEmpty.back().grams);
  TEST_ASSERT_EQUAL(1, static_cast<int>(f.view().emptyWeights.size()));
  TEST_ASSERT_EQUAL(T::empty_saved, f.view().message.key);
  TEST_ASSERT_FALSE(f.view().busy);

  f.tick(3000, 2.0F, true);  // nothing on the scale
  TEST_ASSERT_FALSE(f.saveEmptySpool("air"));
  TEST_ASSERT_EQUAL(T::empty_save_range, f.view().message.key);
  TEST_ASSERT_EQUAL(1, static_cast<int>(b.savedEmpty.size()));
}

// ---- Firmware updates ----

FirmwareOffer offerOf(const std::string& version, const std::vector<std::uint8_t>& image) {
  FirmwareOffer o;
  o.version = version;
  o.size = static_cast<std::int64_t>(image.size());
  o.sha256 = std::string(64, 'a');
  o.signature = "MEUCIQ==";
  return o;
}

struct FakeSource : OtaSource {
  std::vector<std::uint8_t> image;
  std::size_t chunk = 1000;
  int failEvery = 0;  // fail every n-th fetch once
  int fetches = 0;
  long fetch(const std::string&, std::int64_t offset, const ChunkSink& sink, Problem& p) override {
    ++fetches;
    if (failEvery > 0 && fetches % failEvery == 0) {
      p = Problem{"net", "cut", 0, -1};
      return -1;
    }
    const std::size_t n = std::min(chunk, image.size() - static_cast<std::size_t>(offset));
    if (!sink(image.data() + offset, n)) return -1;
    return static_cast<long>(n);
  }
};

struct FakeTarget : OtaTarget {
  std::vector<std::uint8_t> written;
  bool began = false, aborted = false, finished = false, refuse = false;
  bool begin(std::int64_t) override { return began = true; }
  bool write(const std::uint8_t* d, std::size_t n) override {
    if (refuse) return false;
    written.insert(written.end(), d, d + n);
    return true;
  }
  void abort() override { aborted = true; }
  bool finish() override { return finished = true; }
};

// FakeCrypto "hashes" by counting bytes; the offer's sha256 says what it wants.
struct FakeCrypto : OtaCrypto {
  bool key = true;
  bool goodSignature = true;
  std::size_t bytes = 0;
  std::string want = std::string(64, 'a');
  std::string signedMessage;
  bool hasKey() const override { return key; }
  void hashStart() override { bytes = 0; }
  void hashUpdate(const std::uint8_t*, std::size_t n) override { bytes += n; }
  std::string hashHex() override { return bytes > 0 ? want : std::string(64, '0'); }
  bool verify(const std::string& message, const std::string&) override {
    signedMessage = message;
    return goodSignature;
  }
};

void test_version_order() {
  TEST_ASSERT_TRUE(versionNewer("0.2.2", "0.2.1"));
  TEST_ASSERT_TRUE(versionNewer("0.10.0", "0.9.9"));
  TEST_ASSERT_FALSE(versionNewer("0.2.1", "0.2.1"));
  TEST_ASSERT_FALSE(versionNewer("0.2.0", "0.2.1"));
  TEST_ASSERT_FALSE(versionNewer("v1", "0.2.1"));
  TEST_ASSERT_FALSE(versionNewer("1.2", "0.2.1"));
  TEST_ASSERT_TRUE(versionNewer("0.2.2", "0.0.0-dev"));  // a dev build takes a release
  TEST_ASSERT_EQUAL_STRING("pcl-spool-station firmware v1\nversion=0.2.2\nsize=12\nsha256=ab\n",
                           firmwareMessage("0.2.2", 12, "ab").c_str());
}

void test_an_update_is_fetched_checked_and_set_to_boot() {
  FakeSource src;
  src.image.assign(4500, 0x5a);
  src.failEvery = 3;  // every third fetch fails once: tried again
  FakeTarget target;
  FakeCrypto crypto;
  std::vector<int> seen;
  Problem p;
  const auto o = offerOf("0.2.2", src.image);
  TEST_ASSERT_EQUAL(static_cast<int>(OtaOutcome::ok),
                    static_cast<int>(runOta(o, "0.2.1", src, target, crypto, [&](int pc) { seen.push_back(pc); }, p)));
  TEST_ASSERT_TRUE(target.finished);
  TEST_ASSERT_FALSE(target.aborted);
  TEST_ASSERT_TRUE(target.written == src.image);
  TEST_ASSERT_EQUAL(100, seen.back());
  TEST_ASSERT_EQUAL_STRING(firmwareMessage("0.2.2", 4500, o.sha256).c_str(), crypto.signedMessage.c_str());
}

void test_a_bad_update_never_boots() {
  std::vector<std::uint8_t> image(3000, 1);
  Problem p;
  auto run = [&](FakeSource& src, FakeTarget& t, FakeCrypto& c, const FirmwareOffer& o, const char* running) {
    return runOta(o, running, src, t, c, nullptr, p);
  };
  {
    FakeSource s; s.image = image; FakeTarget t; FakeCrypto c; c.goodSignature = false;
    TEST_ASSERT_EQUAL(static_cast<int>(OtaOutcome::signature), static_cast<int>(run(s, t, c, offerOf("0.2.2", image), "0.2.1")));
    TEST_ASSERT_TRUE(t.aborted); TEST_ASSERT_FALSE(t.finished);
  }
  {
    FakeSource s; s.image = image; FakeTarget t; FakeCrypto c; c.want = std::string(64, 'b');
    TEST_ASSERT_EQUAL(static_cast<int>(OtaOutcome::digest), static_cast<int>(run(s, t, c, offerOf("0.2.2", image), "0.2.1")));
    TEST_ASSERT_TRUE(t.aborted); TEST_ASSERT_FALSE(t.finished);
  }
  {
    FakeSource s; s.image = image; s.failEvery = 1; FakeTarget t; FakeCrypto c;  // every fetch fails
    TEST_ASSERT_EQUAL(static_cast<int>(OtaOutcome::network), static_cast<int>(run(s, t, c, offerOf("0.2.2", image), "0.2.1")));
    TEST_ASSERT_TRUE(t.aborted); TEST_ASSERT_EQUAL(3, s.fetches);
  }
  {
    FakeSource s; s.image = image; FakeTarget t; t.refuse = true; FakeCrypto c;
    TEST_ASSERT_EQUAL(static_cast<int>(OtaOutcome::write), static_cast<int>(run(s, t, c, offerOf("0.2.2", image), "0.2.1")));
    TEST_ASSERT_TRUE(t.aborted);
  }
  {
    FakeSource s; s.image = image; FakeTarget t; FakeCrypto c;
    TEST_ASSERT_EQUAL(static_cast<int>(OtaOutcome::not_newer), static_cast<int>(run(s, t, c, offerOf("0.2.0", image), "0.2.1")));
    TEST_ASSERT_FALSE(t.began);
    c.key = false;
    TEST_ASSERT_EQUAL(static_cast<int>(OtaOutcome::no_key), static_cast<int>(run(s, t, c, offerOf("0.2.2", image), "0.2.1")));
    FirmwareOffer bad = offerOf("0.2.2", image);
    bad.sha256 = "XYZ";
    c.key = true;
    TEST_ASSERT_EQUAL(static_cast<int>(OtaOutcome::bad_offer), static_cast<int>(run(s, t, c, bad, "0.2.1")));
    TEST_ASSERT_FALSE(t.began);
  }
}

void test_the_station_shows_an_offer_it_takes() {
  FakeBackend b = makeBackend();
  FakeTag tag;
  Flow f(b, tag, noCache);
  f.setRunning("0.2.1");
  std::vector<std::uint8_t> image(100, 1);

  b.firmware = offerOf("0.2.1", image);  // what it runs: nothing to show
  f.tick(0, 0.0F, false);
  TEST_ASSERT_FALSE(f.view().update.has_value());

  b.firmware = offerOf("0.2.2", image);
  f.tick(20000, 0.0F, false);
  TEST_ASSERT_TRUE(f.view().update.has_value());
  TEST_ASSERT_EQUAL_STRING("0.2.2", f.view().update->version.c_str());

  f.putOffUpdate();  // later: hidden until another version comes
  f.tick(40000, 0.0F, false);
  TEST_ASSERT_FALSE(f.view().update.has_value());
  b.firmware = offerOf("0.2.3", image);
  f.tick(60000, 0.0F, false);
  TEST_ASSERT_EQUAL_STRING("0.2.3", f.view().update->version.c_str());

  b.firmware.reset();  // withdrawn on the page
  f.tick(80000, 0.0F, false);
  TEST_ASSERT_FALSE(f.view().update.has_value());
}

void test_state_reads_a_firmware_offer() {
  std::optional<Selection> sel;
  std::optional<Prefs> prefs;
  std::optional<FirmwareOffer> fw;
  TEST_ASSERT_TRUE(parseState(R"({"selection":null,"firmware":{"version":"0.2.2","size":1534976,"sha256":"ab","signature":"MEU="}})",
                              sel, prefs, &fw));
  TEST_ASSERT_TRUE(fw.has_value());
  TEST_ASSERT_EQUAL_STRING("0.2.2", fw->version.c_str());
  TEST_ASSERT_TRUE(fw->size == 1534976);
  TEST_ASSERT_TRUE(parseState(R"({"selection":null})", sel, prefs, &fw));
  TEST_ASSERT_FALSE(fw.has_value());
}

void test_state_posts_and_page_selection() {
  FakeBackend b = makeBackend();
  FakeTag tag;
  Flow f(b, tag, noCache);
  f.tick(0, 0.0F, false);
  TEST_ASSERT_EQUAL(1, b.states);
  f.tick(500, 0.0F, false);  // nothing moved: wait 10 s
  f.tick(5000, 0.0F, false);
  TEST_ASSERT_EQUAL(1, b.states);
  f.tick(5200, 250.0F, false);  // moved: posted at once
  TEST_ASSERT_EQUAL(2, b.states);
  f.tick(5700, 260.0F, false);  // moved again, but within a second of the last post
  TEST_ASSERT_EQUAL(2, b.states);
  f.tick(6300, 260.0F, false);
  TEST_ASSERT_EQUAL(3, b.states);

  b.selection = Selection{"spool", 7, ""};
  f.tick(17000, 250.0F, false);
  TEST_ASSERT_EQUAL(Screen::spool, f.view().screen);
  TEST_ASSERT_EQUAL(7, f.view().spool->id);

  b.offline = true;
  f.tick(28000, 250.0F, false);
  TEST_ASSERT_FALSE(f.view().online);
}

void test_back_and_home() {
  FakeBackend b = makeBackend();
  FakeTag tag;
  Flow f(b, tag, noCache);
  f.chooseSpool();
  f.pickMaterial(0);
  f.back();
  TEST_ASSERT_EQUAL(Screen::materials, f.view().screen);
  f.back();
  TEST_ASSERT_EQUAL(Screen::home, f.view().screen);
  f.tagArrived("E0040108AAAAAAAA", tag.mem);
  f.home();
  TEST_ASSERT_FALSE(f.view().spool.has_value());
  f.tagLeft();
  TEST_ASSERT_FALSE(f.view().tagPresent);
}

void test_server_url_as_typed() {
  TEST_ASSERT_EQUAL_STRING("https://connect.example", normalizeServerUrl("Https://Connect.Example/").c_str());
  TEST_ASSERT_EQUAL_STRING("http://192.0.2.10:8080", normalizeServerUrl("  HTTP://192.0.2.10:8080  ").c_str());
  TEST_ASSERT_EQUAL_STRING("https://connect.example/Base/Path",
                           normalizeServerUrl("https://CONNECT.example/Base/Path//").c_str());
  TEST_ASSERT_EQUAL_STRING("", normalizeServerUrl("Ftp://connect.example").c_str());
  TEST_ASSERT_EQUAL_STRING("", normalizeServerUrl("connect.example").c_str());
  TEST_ASSERT_EQUAL_STRING("", normalizeServerUrl("   ").c_str());
}

void test_back_from_look_goes_where_it_came_from() {
  FakeBackend b = makeBackend();
  FakeTag tag;
  Flow f(b, tag, noCache);
  // From the setup screen (home while there is no server yet).
  f.openLook();
  f.back();
  TEST_ASSERT_EQUAL(Screen::home, f.view().screen);
  // From the settings.
  f.openSettings();
  f.openLook();
  f.back();
  TEST_ASSERT_EQUAL(Screen::settings, f.view().screen);
}

const char* kFrench = R"({"format":"pss-lang/1","code":"fr","name":"Français","texts":{"home_title":"Balance"}})";
const char* kOcean = R"({"format":"pss-skin/1","id":"ocean","name":"Ocean","colors":{"accent":"#1E88E5"}})";

void test_language_and_skin_from_the_server() {
  FakeBackend b = makeBackend();
  b.files["lang/fr"] = kFrench;
  b.files["skin/ocean"] = kOcean;
  FakeTag tag;
  MemCache cache;
  Flow f(b, tag, cache);
  std::vector<std::string> kept;
  f.onPrefs = [&](const std::string& l, const std::string& s, bool pending) {
    kept.push_back(l + "/" + s + (pending ? "/pending" : ""));
  };

  TEST_ASSERT_TRUE(f.connect());
  f.openLook();
  TEST_ASSERT_EQUAL(Screen::look, f.view().screen);
  TEST_ASSERT_FALSE(f.view().lookOffline);
  TEST_ASSERT_EQUAL(3, static_cast<int>(f.view().languages.size()));

  f.chooseLanguage(2);  // fr: loaded once, kept in the cache
  TEST_ASSERT_EQUAL_STRING("Balance", f.view().texts->tr(T::home_title));
  TEST_ASSERT_EQUAL(1, static_cast<int>(cache.files.count("lang/fr")));
  f.chooseSkin(1);
  TEST_ASSERT_EQUAL_HEX32(0x1E88E5, f.view().skin.accent);
  TEST_ASSERT_EQUAL_STRING("fr/ocean", kept.back().c_str());

  // The page changes the skin: the state answer brings it.
  b.prefs = Prefs{"fr", "r1", "voron_red", ""};
  f.tick(0, 0.0F, false);
  TEST_ASSERT_EQUAL_STRING("voron_red", f.view().skin.id.c_str());

  // After a restart the cache serves French without the network.
  FakeBackend off = makeBackend();
  off.offline = true;
  Flow g(off, tag, cache);
  g.boot("fr", "ocean", false);
  TEST_ASSERT_EQUAL_STRING("Balance", g.view().texts->tr(T::home_title));
  TEST_ASSERT_EQUAL_HEX32(0x1E88E5, g.view().skin.accent);

  int files = 0;
  for (const auto& c : b.calls) files += c.rfind("file:", 0) == 0 ? 1 : 0;
  TEST_ASSERT_EQUAL(2, files);
}

void test_choice_offline_wins_on_the_next_hello() {
  FakeBackend b = makeBackend();
  b.offline = true;
  FakeTag tag;
  MemCache cache;
  Flow f(b, tag, cache);
  bool pending = false;
  f.onPrefs = [&](const std::string&, const std::string&, bool p) { pending = p; };

  f.openLook();
  TEST_ASSERT_TRUE(f.view().lookOffline);
  TEST_ASSERT_EQUAL(2, static_cast<int>(f.view().languages.size()));  // built in only
  f.chooseLanguage(0);  // en
  TEST_ASSERT_TRUE(pending);
  TEST_ASSERT_EQUAL_STRING("en", f.view().texts->code().c_str());

  b.offline = false;
  TEST_ASSERT_TRUE(f.connect());
  TEST_ASSERT_EQUAL_STRING("en", b.held.lang.c_str());  // the server took the station's choice
  TEST_ASSERT_EQUAL_STRING("en", f.view().texts->code().c_str());
  TEST_ASSERT_FALSE(pending);
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_base64_round_trip);
  RUN_TEST(test_uid_and_station_id);
  RUN_TEST(test_user_blocks);
  RUN_TEST(test_http_date);
  RUN_TEST(test_format_grams);
  RUN_TEST(test_every_text_in_both_languages);
  RUN_TEST(test_language_file);
  RUN_TEST(test_skins);
  RUN_TEST(test_weight_filter_tare_calibrate_steady);
  RUN_TEST(test_weight_filter_holds_the_shown_gram);
  RUN_TEST(test_parse_tag_and_plan);
  RUN_TEST(test_bodies);
  RUN_TEST(test_known_tag_opens_its_spool_and_books);
  RUN_TEST(test_auto_book_books_once_and_taking_off_goes_home);
  RUN_TEST(test_without_auto_book_nothing_is_booked_but_taking_off_goes_home);
  RUN_TEST(test_tag_taken_away_closes_the_spool_after_a_while);
  RUN_TEST(test_tag_back_or_spool_on_the_scale_keeps_the_spool);
  RUN_TEST(test_new_spool_from_the_start_screen);
  RUN_TEST(test_unknown_empty_weight_is_asked_once);
  RUN_TEST(test_choose_spool_then_write_a_blank_tag);
  RUN_TEST(test_write_gives_up_after_three_tries);
  RUN_TEST(test_new_spool_from_the_scale);
  RUN_TEST(test_fingerprint_forms);
  RUN_TEST(test_ca_pem);
  RUN_TEST(test_split_url);
  RUN_TEST(test_a_new_server_needs_a_new_token);
  RUN_TEST(test_failure_detail);
  RUN_TEST(test_untrusted_server_says_why_once);
  RUN_TEST(test_unreachable_server_says_where);
  RUN_TEST(test_key_and_code);
  RUN_TEST(test_with_key);
  RUN_TEST(test_pairing_screen_until_paired);
  RUN_TEST(test_refused_key_while_working);
  RUN_TEST(test_slot_and_take_out);
  RUN_TEST(test_a_refused_slot_says_why);
  RUN_TEST(test_an_empty_spool_is_saved_for_every_station);
  RUN_TEST(test_version_order);
  RUN_TEST(test_an_update_is_fetched_checked_and_set_to_boot);
  RUN_TEST(test_a_bad_update_never_boots);
  RUN_TEST(test_the_station_shows_an_offer_it_takes);
  RUN_TEST(test_state_reads_a_firmware_offer);
  RUN_TEST(test_state_posts_and_page_selection);
  RUN_TEST(test_back_and_home);
  RUN_TEST(test_server_url_as_typed);
  RUN_TEST(test_back_from_look_goes_where_it_came_from);
  RUN_TEST(test_language_and_skin_from_the_server);
  RUN_TEST(test_choice_offline_wins_on_the_next_hello);
  return UNITY_END();
}
