#include "core/ota.hpp"

#include <cstdio>

namespace pss {

namespace {

// threeNumbers reads x.y.z with up to four digits each.
bool threeNumbers(const std::string& v, int out[3]) {
  int part = 0;
  int digits = 0;
  out[0] = out[1] = out[2] = 0;
  for (char c : v) {
    if (c == '.') {
      if (digits == 0 || ++part > 2) return false;
      digits = 0;
    } else if (c >= '0' && c <= '9') {
      if (++digits > 4) return false;
      out[part] = out[part] * 10 + (c - '0');
    } else {
      return false;
    }
  }
  return part == 2 && digits > 0;
}

bool lowerHex(const std::string& s, std::size_t n) {
  if (s.size() != n) return false;
  for (char c : s) {
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
  }
  return true;
}

}  // namespace

std::string firmwareMessage(const std::string& version, std::int64_t size, const std::string& sha256) {
  return "pcl-spool-station firmware v1\nversion=" + version + "\nsize=" + std::to_string(size) +
         "\nsha256=" + sha256 + "\n";
}

bool versionNewer(const std::string& a, const std::string& b) {
  int x[3];
  int y[3];
  if (!threeNumbers(a, x)) return false;
  if (!threeNumbers(b, y)) return true;  // a dev build ("0.0.0-dev") takes any release
  for (int i = 0; i < 3; ++i) {
    if (x[i] != y[i]) return x[i] > y[i];
  }
  return false;
}

bool offerValid(const FirmwareOffer& o) {
  int v[3];
  return threeNumbers(o.version, v) && o.size > 0 && o.size <= kMaxFirmwareBytes && lowerHex(o.sha256, 64) &&
         !o.signature.empty() && o.signature.size() <= 144;  // base64 of a DER P-384 signature (<= 104 bytes)
}

const char* otaReason(OtaOutcome o) {
  switch (o) {
    case OtaOutcome::ok: return "ok";
    case OtaOutcome::no_key: return "no firmware key in this build";
    case OtaOutcome::not_newer: return "not newer than the running firmware";
    case OtaOutcome::bad_offer: return "offer unreadable";
    case OtaOutcome::network: return "download failed";
    case OtaOutcome::write: return "flash write failed";
    case OtaOutcome::digest: return "SHA-256 does not match";
    case OtaOutcome::signature: return "signature does not match";
    case OtaOutcome::boot: return "could not switch to the new firmware";
  }
  return "?";
}

OtaOutcome runOta(const FirmwareOffer& offer, const std::string& running, OtaSource& source, OtaTarget& target,
                  OtaCrypto& crypto, const std::function<void(int)>& progress, Problem& problem) {
  if (!crypto.hasKey()) return OtaOutcome::no_key;
  if (!offerValid(offer)) return OtaOutcome::bad_offer;
  if (!versionNewer(offer.version, running)) return OtaOutcome::not_newer;
  if (!target.begin(offer.size)) return OtaOutcome::write;

  crypto.hashStart();
  std::int64_t done = 0;
  bool writeFailed = false;
  const ChunkSink sink = [&](const std::uint8_t* data, std::size_t len) {
    if (static_cast<std::int64_t>(len) > offer.size - done || !target.write(data, len)) {
      writeFailed = true;
      return false;
    }
    crypto.hashUpdate(data, len);
    done += static_cast<std::int64_t>(len);
    return true;
  };

  int lastPercent = -1;
  while (done < offer.size) {
    long got = -1;
    for (int attempt = 0; attempt < 3 && got <= 0 && !writeFailed; ++attempt) {
      const std::int64_t before = done;
      got = source.fetch(offer.sha256, done, sink, problem);
      // A chunk cut off half way was written already: go on from there.
      if (got <= 0 && done > before) got = static_cast<long>(done - before);
    }
    if (writeFailed) {
      target.abort();
      return OtaOutcome::write;
    }
    if (got <= 0) {
      target.abort();
      return OtaOutcome::network;
    }
    const int percent = static_cast<int>(done * 100 / offer.size);
    if (percent != lastPercent && progress) progress(percent);
    lastPercent = percent;
  }

  if (crypto.hashHex() != offer.sha256) {
    target.abort();
    return OtaOutcome::digest;
  }
  if (!crypto.verify(firmwareMessage(offer.version, offer.size, offer.sha256), offer.signature)) {
    target.abort();
    return OtaOutcome::signature;
  }
  if (!target.finish()) return OtaOutcome::boot;
  return OtaOutcome::ok;
}

}  // namespace pss
