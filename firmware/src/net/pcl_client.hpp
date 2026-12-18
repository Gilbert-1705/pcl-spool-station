// The device API over HTTP(S), with the PCL API token.
#pragma once

#include <string>

#include "core/flow.hpp"
#include "core/ota.hpp"
#include "core/tls.hpp"

namespace pss {

class PclClient : public Backend, public OtaSource {
 public:
  // server: http(s)://host[:port]; module: the namespace the extension is
  // mounted under.
  void configure(const std::string& server, const std::string& token, const std::string& module,
                 const std::string& station, const std::string& firmware, const TlsTrust& tls);

  // setPairing sets the station key sent with every request that speaks for
  // the station, and the code sent with hello while it is not paired.
  void setPairing(const std::string& key, const std::string& code) {
    key_ = key;
    code_ = code;
  }

  // seenFingerprint is the SHA-256 of the certificate the https server last
  // showed (AB:CD:...), or "" before the first https connection. The setup
  // shows it so it can be compared and pinned.
  const std::string& seenFingerprint() const { return seen_; }

  Result<Hello> hello(const std::string& lang, const std::string& skin, bool prefsChanged) override;
  Result<StateAnswer> state(float grossG, bool stable, const std::string& tagUid, const std::string& screen,
                            std::int64_t spoolId) override;
  Result<Assets> assets() override;
  Result<Prefs> setPrefs(const std::string& lang, const std::string& skin) override;
  Result<std::string> languageFile(const std::string& code) override;
  Result<std::string> skinFile(const std::string& id) override;
  Result<TagView> readTag(const std::string& uid, const std::vector<std::uint8_t>& memory) override;
  Result<Page> materials(const std::string& query, int offset, bool inStock) override;
  Result<Page> spools(const std::string& material, int offset) override;
  Result<SpoolView> spool(std::int64_t id) override;
  Result<std::vector<PrinterRow>> printers() override;
  Result<SpoolView> weigh(std::int64_t id, float grossG, float emptyG) override;
  Result<std::vector<EmptyWeight>> saveEmptyWeight(const std::string& label, float grams) override;
  Result<bool> firmwareResult(const std::string& version, bool ok, const std::string& reason) override;
  // fetch streams up to 256 KiB of the offered firmware image into sink.
  long fetch(const std::string& sha256, std::int64_t offset, const ChunkSink& sink, Problem& problem) override;
  Result<SpoolView> createSpool(const std::string& material, float grossG, float emptyG) override;
  Result<SpoolView> assign(std::int64_t id, const std::string& printer, const std::string& tool) override;
  Result<SpoolView> unassign(std::int64_t id, const std::string& printer, const std::string& tool) override;
  Result<Plan> plan(const std::string& uid, std::int64_t spool, const std::vector<std::uint8_t>& memory) override;
  Result<TagView> confirm(const std::string& uid, const std::string& token,
                          const std::vector<std::uint8_t>& memory) override;

 private:
  struct Answer {
    int status = 0;  // 0: no answer
    bool tls = false;  // the server's certificate was not trusted
    std::string why;   // with no answer: where it failed (DNS, connection, TLS), shown and logged
    std::string body;
    long streamed = -1;  // with a sink: the bytes handed to it, -1 when it refused or the stream broke
  };

  // request sends one request. With a sink, a 200 answer's body is handed to
  // it in pieces instead of being kept in body (firmware images).
  Answer request(const char* method, const std::string& path, const std::string& body,
                 const ChunkSink* sink = nullptr);
  Result<SpoolView> spoolAnswer(const Answer& a);
  Result<std::string> file(const std::string& path);
  Problem problemOf(const Answer& a) const;

  std::string base_;
  std::string token_;
  std::string station_;
  std::string firmware_;
  TlsTrust tls_;
  std::string seen_;
  std::string key_;
  std::string code_;
};

}  // namespace pss
