#include "app/app.hpp"

#include <Arduino.h>
#include <esp_random.h>
#include <WiFi.h>
#include <Wire.h>
#include <esp_mac.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/semphr.h>
#include <Preferences.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>

#include "app/asset_store.hpp"
#include "app/config.hpp"
#include "core/codec.hpp"
#include "hal/board.hpp"
#include "hal/display.hpp"
#include "hal/nfc.hpp"
#include "hal/ota.hpp"
#include "hal/scale.hpp"
#include "net/pcl_client.hpp"
#include "net/portal.hpp"
#include "ui/boot.hpp"

#ifndef PSS_VERSION
#define PSS_VERSION "0.0.0-dev"
#endif

namespace pss {

namespace {
// logBus writes the addresses that answer on an I2C bus to the serial console.
void logBus(TwoWire& bus, const char* name, int sda, int scl) {
  std::string found;
  for (std::uint8_t a = 1; a < 127; ++a) {
    bus.beginTransmission(a);
    if (bus.endTransmission() == 0) {
      char hex[8];
      std::snprintf(hex, sizeof hex, " 0x%02X", a);
      found += hex;
    }
  }
  Serial.printf("[i2c] %s (SDA %d, SCL %d):%s\n", name, sda, scl, found.empty() ? " nothing answers" : found.c_str());
}
}  // namespace

namespace {

// setupPassword makes the setup network's password: 10 characters from a set
// without look-alikes, from the hardware random number generator. It is shown
// on the screen, so only someone at the station can join.
std::string setupPassword() {
  static const char kSet[] = "abcdefghjkmnpqrstuvwxyz23456789";
  std::string out;
  for (int i = 0; i < 10; ++i) out += kSet[esp_random() % (sizeof(kSet) - 1)];
  return out;
}

// newStationKey makes the key that proves the station to the module. A new
// key needs a new pairing on the page.
std::string newStationKey() {
  std::uint8_t random[32];
  esp_fill_random(random, sizeof(random));
  return makeStationKey(random);
}

Config config;
Scale scale;
NfcReader reader;
PclClient client;
FlashAssets assets;
Flow* flow = nullptr;

QueueHandle_t actions = nullptr;
SemaphoreHandle_t lock = nullptr;
View shared;
Status status;
std::uint32_t sharedRevision = 1;
bool connected = false;

void publish() {
  if (flow == nullptr) return;
  xSemaphoreTake(lock, portMAX_DELAY);
  shared = flow->view();
  status.wifi = WiFi.status() == WL_CONNECTED;
  status.scale = scale.present();
  status.portal = portalActive();
  status.flipped = config.flipped;
  status.autoBook = config.autoBook;
  status.calibrated = scale.calibration().countsPerGram != Calibration{}.countsPerGram;
  status.brightness = config.brightness;
  status.tlsSeen = client.seenFingerprint();
  ++sharedRevision;
  xSemaphoreGive(lock);
}

void restartSoon() {
  delay(500);
  ESP.restart();
}

std::string seenFingerprint() { return client.seenFingerprint(); }

// newPairCode shows a new code; the server takes it with the next hello.
void newPairCode() {
  const std::string code = makeCode(esp_random());
  if (lock != nullptr) xSemaphoreTake(lock, portMAX_DELAY);
  status.pairCode = code;
  if (lock != nullptr) xSemaphoreGive(lock);
}

// rekey makes a new key, so the station must be paired again, with a new code.
void rekey() {
  config.stationKey = newStationKey();
  config.paired = false;
  saveConfig(config);
  newPairCode();
  client.setPairing(config.stationKey, status.pairCode);
}

// ---- Firmware updates ----
//
// The version being installed is kept in NVS before the restart. The first
// answer of the server after the start proves the new firmware (network,
// TLS, key); then it is kept and the outcome reported. Without that answer
// within kProveMs the bootloader goes back to the previous firmware, which
// finds the version it did not become and reports "rolled_back".

constexpr std::uint32_t kProveMs = 180000;
bool proving = false;  // this firmware runs for the first time after an update
std::uint32_t provingSince = 0;

std::string pendingUpdate() {
  Preferences p;
  if (!p.begin("pss-ota", true)) return "";
  const std::string v = p.getString("pending", "").c_str();
  p.end();
  return v;
}

void setPendingUpdate(const std::string& version) {
  Preferences p;
  if (!p.begin("pss-ota", false)) return;
  if (version.empty()) {
    p.remove("pending");
  } else {
    p.putString("pending", version.c_str());
  }
  p.end();
}

// reportUpdate tells the server what became of the last update, once the
// station is online again.
void reportUpdate() {
  const std::string pending = pendingUpdate();
  if (pending.empty()) return;
  const bool ok = pending == PSS_VERSION;
  if (!client.firmwareResult(pending, ok, ok ? "" : "rolled_back")) return;  // the next answer tries again
  setPendingUpdate("");
  flow->say(ok ? T::update_done : T::update_rolled_back, pending, !ok);
}

void installUpdate() {
  const std::optional<FirmwareOffer> offer = flow->view().update;
  if (!offer) return;
  FlashSlot slot;
  FirmwareCrypto crypto;
  Problem problem;
  Serial.printf("[ota] installing %s (%lld bytes)\n", offer->version.c_str(), static_cast<long long>(offer->size));
  flow->updateProgress(0);
  publish();
  const OtaOutcome out = runOta(*offer, PSS_VERSION, client, slot, crypto,
                                [](int percent) {
                                  flow->updateProgress(percent);
                                  publish();
                                },
                                problem);
  if (out == OtaOutcome::ok) {
    setPendingUpdate(offer->version);
    Serial.println("[ota] written and checked, restarting");
    restartSoon();
    return;
  }
  Serial.printf("[ota] failed: %s %s\n", otaReason(out), problem.detail.c_str());
  flow->updateProgress(-1);
  client.firmwareResult(offer->version, false, otaReason(out));
  // An image that is wrong stays wrong: it is not offered on the screen
  // again. A broken connection or a flash error may be tried again.
  if (out != OtaOutcome::network && out != OtaOutcome::write) flow->putOffUpdate();
  flow->say(T::update_failed, otaReason(out), true);
}

void joinWifi() {
  WiFi.mode(WIFI_STA);
  WiFi.setHostname(status.apName.c_str());
  WiFi.begin(config.wifiSsid.c_str(), config.wifiPass.c_str());
}

// closeSetup ends the setup and goes back to the home Wi-Fi. While the setup
// was open the station could not reach the server, so a new firmware gets
// its full time to prove itself again.
void closeSetup() {
  portalStop();
  provingSince = millis();
  joinWifi();
}

void portalSaved(const Config& c) {
  Config merged = c;
  merged.cal = scale.calibration();
  merged.flipped = config.flipped;
  merged.autoBook = config.autoBook;
  merged.brightness = config.brightness;
  merged.module = config.module;
  merged.skin = config.skin;
  merged.prefsPending = c.lang != config.lang || config.prefsPending;
  merged.stationKey = config.stationKey;
  merged.paired = config.paired;
  saveConfig(merged);
  restartSoon();
}

void handle(const Action& a) {
  Flow& f = *flow;
  switch (a.act) {
    case Act::home: f.home(); break;
    case Act::back: f.back(); break;
    case Act::settings: f.openSettings(); break;
    case Act::create_spool: f.createSpool(); break;
    case Act::choose_spool: f.chooseSpool(); break;
    case Act::search: f.search(a.text); break;
    case Act::toggle_stock: f.toggleStock(); break;
    case Act::more_materials: f.moreMaterials(); break;
    case Act::pick_material: f.pickMaterial(static_cast<std::size_t>(a.a)); break;
    case Act::more_spools: f.moreSpools(); break;
    case Act::pick_spool: f.pickSpool(static_cast<std::size_t>(a.a)); break;
    case Act::add_spool: f.addSpoolFromScale(); break;
    case Act::book: f.book(); break;
    case Act::empty_weight: f.pickEmptyWeight(a.value); break;
    case Act::write_tag:
      reader.hold(true);
      f.writeTag();
      reader.hold(false);
      break;
    case Act::choose_slot: f.chooseSlot(); break;
    case Act::pick_slot: f.pickSlot(static_cast<std::size_t>(a.a), static_cast<std::size_t>(a.b)); break;
    case Act::take_out: f.takeOut(); break;
    case Act::dismiss: f.dismissMessage(); break;
    case Act::open_look: f.openLook(); break;
    case Act::pick_lang: f.chooseLanguage(static_cast<std::size_t>(a.a)); break;
    case Act::pick_skin: f.chooseSkin(static_cast<std::size_t>(a.a)); break;
    case Act::tare:
      scale.tare();
      saveCalibration(scale.calibration());
      f.say(T::settings_tared, "", false);
      break;
    case Act::save_empty_spool:
      f.saveEmptySpool(a.text);
      break;
    case Act::calibrate:
      if (scale.calibrate(a.value)) {
        saveCalibration(scale.calibration());
        f.say(T::settings_calibrated, formatGrams(a.value), false);
      } else {
        f.say(T::settings_calibrate_refused, "", true);
      }
      break;
    case Act::set_brightness:
      config.brightness = static_cast<std::uint8_t>(std::max(20, std::min(255, a.a)));
      saveConfig(config);
      displaySetBrightness(config.brightness);
      break;
    case Act::toggle_auto_book:
      config.autoBook = !config.autoBook;
      saveConfig(config);
      f.setAutoBook(config.autoBook);
      break;
    case Act::flip:
      config.flipped = !config.flipped;
      saveConfig(config);
      break;
    case Act::open_portal:
      if (!portalActive()) {
        connected = false;
        f.setOnline(false);
        portalStart(config, status.apName, status.apPass, portalSaved, seenFingerprint);
      }
      break;
    case Act::restart: restartSoon(); break;
    case Act::reset_pairing:
      rekey();
      connected = false;
      break;
    case Act::install_update: installUpdate(); break;
    case Act::decline_update: f.putOffUpdate(); break;
  }
}

void worker(void*) {
  std::uint32_t lastWifiTry = 0;
  std::uint32_t lastHello = 0;

  for (;;) {
    const std::uint32_t now = millis();

    Action a{};
    while (xQueueReceive(actions, &a, 0) == pdTRUE) {
      handle(a);
      publish();
    }

    scale.poll(now);

    switch (reader.poll(now)) {
      case NfcReader::Event::arrived: flow->tagArrived(reader.uid(), reader.memory()); break;
      case NfcReader::Event::left: flow->tagLeft(); break;
      case NfcReader::Event::none: break;
    }

    // The setup of a station already set up closes when its settings are left
    // and after a while; the first setup stays open until it is saved.
    if (portalActive() && config.complete() && (flow->view().screen != Screen::settings || portalExpired())) {
      closeSetup();
      lastWifiTry = now;
      publish();
    }

    if (config.complete() && !portalActive()) {
      if (WiFi.status() == WL_CONNECTED) {
        // A refused key or a lost pairing needs a new hello; tries are spaced.
        if (connected && flow->view().pairing != PairState::paired) connected = false;
        if (!connected && now - lastHello >= 3000) {
          lastHello = now;
          connected = flow->connect();
          if (connected) {
            if (proving) {
              proving = false;
              otaMarkValid();
            }
            reportUpdate();
          }
        }
        if (connected) flow->tick(now, scale.grams(), scale.steady());
      } else {
        connected = false;
        flow->setOnline(false);
        if (now - lastWifiTry > 15000) {
          lastWifiTry = now;
          WiFi.disconnect();
          WiFi.begin(config.wifiSsid.c_str(), config.wifiPass.c_str());
        }
      }
    }

    if (proving && !portalActive() && millis() - provingSince > kProveMs) otaRollback();

    portalLoop();

    // The screen shows the weight live, so publish on every change of it too.
    static float lastG = -1;
    static bool lastSteady = false;
    static std::uint32_t lastRev = 0;
    const View& v = flow->view();
    if (v.revision != lastRev || scale.grams() != lastG || scale.steady() != lastSteady) {
      if (scale.grams() != lastG || scale.steady() != lastSteady) {
        // Weight on screen even while offline (tick is not called then).
        flow->tick(now, scale.grams(), scale.steady());
      }
      lastRev = v.revision;
      lastG = scale.grams();
      lastSteady = scale.steady();
      publish();
    }

    vTaskDelay(pdMS_TO_TICKS(10));
  }
}

}  // namespace

void send(const Action& a) {
  if (actions != nullptr) xQueueSend(actions, &a, 0);
}

bool snapshot(std::uint32_t since, View& view, Status& out) {
  if (lock == nullptr) return false;
  xSemaphoreTake(lock, portMAX_DELAY);
  const bool changed = since != sharedRevision;
  if (changed) {
    view = shared;
    view.revision = sharedRevision;
    out = status;
  }
  xSemaphoreGive(lock);
  return changed;
}

void appStart() {
  config = loadConfig();
  // Local time for the clock on the screen saver: Central European time
  // with summer time. The clock itself comes from the server (pcl_client).
  setenv("TZ", "CET-1CEST,M3.5.0,M10.5.0/3", 1);
  tzset();

  std::uint8_t mac[6] = {};
  esp_read_mac(mac, ESP_MAC_WIFI_STA);
  status.stationId = stationId(mac);
  status.apName = "PCL-Spool-" + status.stationId.substr(status.stationId.size() - 4);
  status.apPass = setupPassword();
  status.server = config.server;
  status.version = PSS_VERSION;
  if (!validStationKey(config.stationKey)) {
    config.stationKey = newStationKey();
    config.paired = false;
    saveConfig(config);
  }
  newPairCode();

  lock = xSemaphoreCreateMutex();
  actions = xQueueCreate(16, sizeof(Action));

  status.brightness = config.brightness;
  displayBegin(config.flipped, config.brightness);
  bootBegin();
  bootProgress(15);

  status.scale = scale.begin(config.cal);
  bootProgress(35);
  status.nfc = reader.begin();
  bootProgress(50);
  // What answers on the two buses tells a missing part from wrong wiring:
  // the NAU7802 answers at 0x2A, the NFC reader at 0x50.
  Serial.printf("[scale] NAU7802 %s\n", status.scale ? "ready" : "not found");
  Serial.printf("[nfc] ST25R3916 %s\n", status.nfc ? "ready" : "not found");
  logBus(Wire, "Wire", board::scale_sda, board::scale_scl);
  logBus(Wire1, "Wire1", board::nfc_sda, board::nfc_scl);

  client.configure(config.server, config.token, config.module, status.stationId, PSS_VERSION, config.tls);
  client.setPairing(config.stationKey, status.pairCode);
  assets.begin();
  bootProgress(65);
  flow = new Flow(client, reader, assets);
  flow->setRunning(PSS_VERSION);
  proving = otaPendingVerify();
  if (proving) Serial.println("[ota] new firmware: kept after the first answer of the server");
  flow->setAutoBook(config.autoBook);
  flow->onPrefs = [](const std::string& lang, const std::string& skin, bool pending) {
    if (config.lang == lang && config.skin == skin && config.prefsPending == pending) return;
    config.lang = lang;
    config.skin = skin;
    config.prefsPending = pending;
    saveConfig(config);
  };
  flow->onPairing = [](PairState state, bool newCode) {
    if (state == PairState::paired && !config.paired) {
      config.paired = true;
      saveConfig(config);
    } else if (state == PairState::required && config.paired) {
      // It was paired and is not any more (unpaired on the page): pair again
      // with a new key, so a copy of the old one is worth nothing.
      rekey();
    } else if (state == PairState::required && newCode) {
      newPairCode();
      client.setPairing(config.stationKey, status.pairCode);
    }
  };
  flow->boot(config.lang, config.skin, config.prefsPending);
  flow->onChange = publish;

  if (config.complete()) {
    joinWifi();
  } else {
    portalStart(config, status.apName, status.apPass, portalSaved, seenFingerprint);
  }

  publish();
  bootProgress(75);
  xTaskCreatePinnedToCore(worker, "pss-worker", 12288, nullptr, 3, nullptr, 0);
}

}  // namespace pss
