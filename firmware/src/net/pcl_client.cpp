#include "net/pcl_client.hpp"

#include "core/codec.hpp"

#include <HTTPClient.h>
#include <sys/time.h>

#include <algorithm>
#include <ctime>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <mbedtls/x509.h>

namespace pss {

namespace {

// takeTime sets the clock from an HTTP Date when it is off by more than a
// minute. The time is only shown (screen saver); nothing depends on it.
void takeTime(const std::string& date) {
  std::int64_t epoch = 0;
  if (!parseHttpDate(date, epoch)) return;
  const std::int64_t now = static_cast<std::int64_t>(time(nullptr));
  if (now > epoch - 60 && now < epoch + 60) return;
  timeval tv{};
  tv.tv_sec = static_cast<time_t>(epoch);
  settimeofday(&tv, nullptr);
}

std::string ipPort(const IPAddress& ip, std::uint16_t port) {
  return std::string(ip.toString().c_str()) + ":" + std::to_string(port);
}

// connectFailure names why a TLS connection did not come about: no TCP
// connection, or the handshake, with mbedTLS' own text (core/tls.hpp).
std::string connectFailure(WiFiClientSecure& secure, const IPAddress& ip, std::uint16_t port) {
  char text[64] = {0};
  const int err = secure.lastError(text, sizeof(text));
  return failureDetail(ipPort(ip, port), 0, "", err, text);
}

// logFailure writes the reason to the serial console, with the free memory:
// a TLS handshake needs some 40 KB in one piece.
void logFailure(const std::string& why) {
  Serial.printf("[pcl] no answer: %s (heap %u, largest %u)\n", why.c_str(),
                static_cast<unsigned>(ESP.getFreeHeap()), static_cast<unsigned>(ESP.getMaxAllocHeap()));
}

}  // namespace

void PclClient::configure(const std::string& server, const std::string& token, const std::string& module,
                          const std::string& station, const std::string& firmware, const TlsTrust& tls) {
  std::string s = server;
  while (!s.empty() && s.back() == '/') s.pop_back();
  base_ = s + "/api/v1/modules/" + module;
  token_ = token;
  station_ = station;
  firmware_ = firmware;
  tls_ = tls;
}

namespace {

// SinkStream passes what HTTPClient::writeToStream writes on to a ChunkSink.
// A refusal (flash write failed) stops the download.
class SinkStream : public Stream {
 public:
  explicit SinkStream(const ChunkSink& sink) : sink_(sink) {}
  using Print::write;
  size_t write(uint8_t b) override { return write(&b, 1); }
  size_t write(const uint8_t* data, size_t len) override {
    if (refused_) return 0;
    if (!sink_(data, len)) {
      refused_ = true;
      return 0;
    }
    handed_ += static_cast<long>(len);
    return len;
  }
  int available() override { return 0; }
  int read() override { return -1; }
  int peek() override { return -1; }
  void flush() override {}
  long handed() const { return handed_; }
  bool refused() const { return refused_; }

 private:
  const ChunkSink& sink_;
  long handed_ = 0;
  bool refused_ = false;
};

}  // namespace

PclClient::Answer PclClient::request(const char* method, const std::string& path, const std::string& body,
                                     const ChunkSink* sink) {
  Answer a;
  if (WiFi.status() != WL_CONNECTED || base_.empty()) return a;

  const std::string url = base_ + path;
  // Every body speaks for the station, so it carries the key (hello adds the
  // pairing code itself; adding the key again changes nothing).
  const std::string sent = withKey(body, key_, "");
  HTTPClient http;
  WiFiClient plain;
  WiFiClientSecure secure;

  Endpoint at;
  if (!splitUrl(url, at)) {
    a.why = "address";
    return a;
  }

  // Resolve first, so a missing DNS entry is told apart from a blocked port.
  IPAddress ip;
  if (WiFi.hostByName(at.host.c_str(), ip) != 1) {
    a.why = "DNS " + at.host;
    logFailure(a.why);
    return a;
  }

  bool ok = false;
  if (at.https) {
    if (tls_.insecure) {
      // Chosen in the setup: encrypted, but any certificate is accepted.
      secure.setInsecure();
    } else if (!tls_.ca.empty()) {
      // The chain and the host name are checked against this CA.
      secure.setCACert(tls_.ca.c_str());
    } else {
      // Pinned certificate: the handshake accepts any certificate, then its
      // SHA-256 must match before a single byte (or the token) is sent.
      // Without a pin nothing is sent; the fingerprint is kept for the setup.
      secure.setInsecure();
      if (!secure.connect(at.host.c_str(), at.port)) {
        a.why = connectFailure(secure, ip, at.port);
        logFailure(a.why);
        return a;
      }
      std::uint8_t got[32];
      if (!secure.getFingerprintSHA256(got)) {
        secure.stop();
        return a;
      }
      seen_ = formatFingerprint(got);
      if (!sameFingerprint(tls_.fingerprint, got)) {
        secure.stop();
        a.tls = true;
        return a;
      }
    }
    ok = http.begin(secure, url.c_str());
  } else {
    ok = http.begin(plain, url.c_str());
  }
  if (!ok) return a;

  http.setTimeout(8000);
  http.setReuse(false);
  http.addHeader("Authorization", ("Bearer " + token_).c_str());
  http.addHeader("Accept", "application/json");
  if (!sent.empty()) http.addHeader("Content-Type", "application/json");

  // The server's Date header sets the station's clock (for the screen
  // saver): no time server needed, nothing beyond the one connection.
  static const char* kHeaders[] = {"Date"};  // collectHeaders wants no const array
  http.collectHeaders(kHeaders, 1);

  const int status =
      http.sendRequest(method, reinterpret_cast<std::uint8_t*>(const_cast<char*>(sent.data())), sent.size());
  if (status > 0 && sink != nullptr && status == 200) {
    // A firmware chunk: hand it over in pieces, never all in RAM.
    // writeToStream reads the body as HTTP sends it, with a length or
    // chunked (PCL answers chunked), and gives SinkStream only the data.
    a.status = status;
    takeTime(std::string(http.header("Date").c_str()));
    SinkStream out(*sink);
    const int written = http.writeToStream(&out);
    a.streamed = out.handed() > 0 ? out.handed() : -1;
    if (out.refused()) {
      a.streamed = -1;
    } else if (written < 0) {
      a.why = std::string("image cut off: ") + HTTPClient::errorToString(written).c_str();
    }
  } else if (status > 0) {
    a.status = status;
    a.body = std::string(http.getString().c_str());
    takeTime(std::string(http.header("Date").c_str()));
  } else {
    char text[64] = {0};
    int err = 0;
    if (at.https) {
      err = secure.lastError(text, sizeof(text));
      if (!tls_.insecure && !tls_.ca.empty() && err == MBEDTLS_ERR_X509_CERT_VERIFY_FAILED) a.tls = true;
    }
    a.why = failureDetail(ipPort(ip, at.port), status, HTTPClient::errorToString(status).c_str(), err, text);
    logFailure(a.why);
  }
  http.end();
  return a;
}

Problem PclClient::problemOf(const Answer& a) const {
  if (a.tls) return Problem{"tls", seen_, 0, -1};
  if (a.status == 0) return Problem{"net", a.why, 0, -1};
  return parseProblem(a.status, a.body);
}

Result<SpoolView> PclClient::spoolAnswer(const Answer& a) {
  if (a.status < 200 || a.status >= 300) return Result<SpoolView>::fail(problemOf(a));
  SpoolView s;
  if (!parseSpool(a.body, "spool", s)) return Result<SpoolView>::fail(Problem{"http/200", "unreadable", 200, -1});
  return Result<SpoolView>::ok(s);
}

Result<Hello> PclClient::hello(const std::string& lang, const std::string& skin, bool prefsChanged) {
  const Answer a = request("POST", "/device/v1/hello",
                           withKey(helloBody(station_, firmware_, lang, skin, prefsChanged), key_, code_));
  Hello h;
  if (a.status != 200 || !parseHello(a.body, h)) return Result<Hello>::fail(problemOf(a));
  return Result<Hello>::ok(h);
}

Result<StateAnswer> PclClient::state(float grossG, bool stable, const std::string& tagUid, const std::string& screen,
                                     std::int64_t spoolId) {
  const Answer a = request("POST", "/device/v1/state", stateBody(station_, grossG, stable, tagUid, screen, spoolId));
  StateAnswer s;
  if (a.status != 200 || !parseState(a.body, s.selection, s.prefs, &s.firmware)) return Result<StateAnswer>::fail(problemOf(a));
  return Result<StateAnswer>::ok(s);
}

Result<Assets> PclClient::assets() {
  const Answer a = request("GET", "/device/v1/assets", "");
  Assets out;
  if (a.status != 200 || !parseAssets(a.body, out)) return Result<Assets>::fail(problemOf(a));
  return Result<Assets>::ok(out);
}

Result<Prefs> PclClient::setPrefs(const std::string& lang, const std::string& skin) {
  const Answer a = request("PATCH", "/device/v1/station", prefsBody(station_, lang, skin));
  Prefs p;
  if (a.status != 200 || !parsePrefs(a.body, p)) return Result<Prefs>::fail(problemOf(a));
  return Result<Prefs>::ok(p);
}

Result<std::vector<EmptyWeight>> PclClient::saveEmptyWeight(const std::string& label, float grams) {
  const Answer a = request("POST", "/device/v1/empty-weights", emptyBody(station_, label, grams));
  std::vector<EmptyWeight> out;
  if (a.status != 200 || !parseEmptyWeights(a.body, out)) return Result<std::vector<EmptyWeight>>::fail(problemOf(a));
  return Result<std::vector<EmptyWeight>>::ok(out);
}

Result<bool> PclClient::firmwareResult(const std::string& version, bool ok, const std::string& reason) {
  const Answer a = request("POST", "/device/v1/firmware/result", resultBody(station_, version, ok, reason));
  if (a.status != 200) return Result<bool>::fail(problemOf(a));
  return Result<bool>::ok(true);
}

long PclClient::fetch(const std::string& sha256, std::int64_t offset, const ChunkSink& sink, Problem& problem) {
  const Answer a = request("POST", "/device/v1/firmware/chunk", chunkBody(station_, sha256, offset), &sink);
  if (a.status != 200) {
    problem = problemOf(a);
    return -1;
  }
  if (a.streamed <= 0) problem = Problem{"net", a.why.empty() ? "image cut off" : a.why, 200, -1};
  return a.streamed;
}

Result<std::string> PclClient::file(const std::string& path) {
  const Answer a = request("GET", path, "");
  if (a.status != 200) return Result<std::string>::fail(problemOf(a));
  return Result<std::string>::ok(a.body);
}

Result<std::string> PclClient::languageFile(const std::string& code) {
  return file("/device/v1/languages/" + urlEncode(code));
}

Result<std::string> PclClient::skinFile(const std::string& id) { return file("/device/v1/skins/" + urlEncode(id)); }

Result<TagView> PclClient::readTag(const std::string& uid, const std::vector<std::uint8_t>& memory) {
  const Answer a = request("POST", "/device/v1/tags/read", tagBody(station_, uid, memory, 0, ""));
  TagView t;
  if (a.status != 200 || !parseTag(a.body, t)) return Result<TagView>::fail(problemOf(a));
  return Result<TagView>::ok(t);
}

Result<Page> PclClient::materials(const std::string& query, int offset, bool inStock) {
  std::string path = "/device/v1/materials?limit=20&offset=" + std::to_string(offset);
  if (!query.empty()) path += "&q=" + urlEncode(query);
  if (inStock) path += "&in_stock=true";
  const Answer a = request("GET", path, "");
  Page p;
  if (a.status != 200 || !parseMaterialPage(a.body, p)) return Result<Page>::fail(problemOf(a));
  return Result<Page>::ok(p);
}

Result<Page> PclClient::spools(const std::string& material, int offset) {
  const Answer a = request("GET",
                           "/device/v1/spools?limit=20&offset=" + std::to_string(offset) +
                               "&material=" + urlEncode(material),
                           "");
  Page p;
  if (a.status != 200 || !parseSpoolPage(a.body, p)) return Result<Page>::fail(problemOf(a));
  return Result<Page>::ok(p);
}

Result<SpoolView> PclClient::spool(std::int64_t id) {
  return spoolAnswer(request("GET", "/device/v1/spools/" + std::to_string(id), ""));
}

Result<std::vector<PrinterRow>> PclClient::printers() {
  const Answer a = request("GET", "/device/v1/printers", "");
  std::vector<PrinterRow> rows;
  if (a.status != 200 || !parsePrinters(a.body, rows)) return Result<std::vector<PrinterRow>>::fail(problemOf(a));
  return Result<std::vector<PrinterRow>>::ok(rows);
}

Result<SpoolView> PclClient::weigh(std::int64_t id, float grossG, float emptyG) {
  return spoolAnswer(
      request("POST", "/device/v1/spools/" + std::to_string(id) + "/weigh", weighBody(station_, grossG, emptyG)));
}

Result<SpoolView> PclClient::createSpool(const std::string& material, float grossG, float emptyG) {
  return spoolAnswer(request("POST", "/device/v1/spools", createBody(station_, material, grossG, emptyG)));
}

Result<SpoolView> PclClient::assign(std::int64_t id, const std::string& printer, const std::string& tool) {
  return spoolAnswer(
      request("POST", "/device/v1/spools/" + std::to_string(id) + "/assign", assignBody(printer, tool)));
}

Result<SpoolView> PclClient::unassign(std::int64_t id, const std::string& printer, const std::string& tool) {
  return spoolAnswer(
      request("DELETE", "/device/v1/spools/" + std::to_string(id) + "/assign", assignBody(printer, tool)));
}

Result<Plan> PclClient::plan(const std::string& uid, std::int64_t spool, const std::vector<std::uint8_t>& memory) {
  const Answer a = request("POST", "/device/v1/tags/plan", tagBody(station_, uid, memory, spool, ""));
  Plan p;
  if (a.status != 200 || !parsePlan(a.body, p)) return Result<Plan>::fail(problemOf(a));
  return Result<Plan>::ok(p);
}

Result<TagView> PclClient::confirm(const std::string& uid, const std::string& token,
                                   const std::vector<std::uint8_t>& memory) {
  const Answer a = request("POST", "/device/v1/tags/confirm", tagBody(station_, uid, memory, 0, token));
  TagView t;
  if (a.status != 200 || !parseTag(a.body, t)) return Result<TagView>::fail(problemOf(a));
  return Result<TagView>::ok(t);
}

}  // namespace pss
