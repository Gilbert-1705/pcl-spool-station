// Firmware updates offered by the extension: the steps that need no
// hardware, so they are tested natively. The station's flash, network and
// mbedTLS come in through OtaSource, OtaTarget and OtaCrypto (hal/ota.cpp,
// net/pcl_client.cpp).
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>

#include "core/model.hpp"

namespace pss {

// The largest image: one app slot of partitions.csv.
constexpr std::int64_t kMaxFirmwareBytes = 0x400000;

// firmwareMessage is what the signature covers, as the extension and
// tools/sign_firmware.py write it.
std::string firmwareMessage(const std::string& version, std::int64_t size, const std::string& sha256);

// versionNewer is true when a is a later x.y.z than b. A version that is not
// three numbers is never newer.
bool versionNewer(const std::string& a, const std::string& b);

// offerValid checks an offer's fields before anything is fetched.
bool offerValid(const FirmwareOffer& o);

using ChunkSink = std::function<bool(const std::uint8_t* data, std::size_t len)>;

// OtaSource fetches the offered image from offset and hands its bytes to
// sink. It answers how many bytes it handed over, or -1 with problem set.
class OtaSource {
 public:
  virtual ~OtaSource() = default;
  virtual long fetch(const std::string& sha256, std::int64_t offset, const ChunkSink& sink, Problem& problem) = 0;
};

// OtaTarget is the free app slot.
class OtaTarget {
 public:
  virtual ~OtaTarget() = default;
  virtual bool begin(std::int64_t size) = 0;
  virtual bool write(const std::uint8_t* data, std::size_t len) = 0;
  virtual void abort() = 0;
  // finish makes the slot the one to boot next. Called only for an image
  // whose digest and signature were checked.
  virtual bool finish() = 0;
};

// OtaCrypto is SHA-256 and the signature check with the key built into the
// firmware.
class OtaCrypto {
 public:
  virtual ~OtaCrypto() = default;
  virtual bool hasKey() const = 0;
  virtual void hashStart() = 0;
  virtual void hashUpdate(const std::uint8_t* data, std::size_t len) = 0;
  virtual std::string hashHex() = 0;  // 64 lowercase hex digits
  virtual bool verify(const std::string& message, const std::string& signatureBase64) = 0;
};

enum class OtaOutcome : std::uint8_t {
  ok,         // checked and set to boot next
  no_key,     // this build has no firmware key: it takes no updates
  not_newer,  // not later than the running version
  bad_offer,  // the offer's fields are wrong
  network,    // the image could not be fetched
  write,      // the flash refused it
  digest,     // the SHA-256 does not match the offer
  signature,  // the signature does not match the key
  boot        // the slot could not be set to boot
};

// otaReason is the short word the station reports for an outcome.
const char* otaReason(OtaOutcome o);

// runOta fetches, writes and checks the offered image. Each chunk is tried
// three times. On any failure the slot is abandoned and the running firmware
// stays. progress gets 0 ... 100.
OtaOutcome runOta(const FirmwareOffer& offer, const std::string& running, OtaSource& source, OtaTarget& target,
                  OtaCrypto& crypto, const std::function<void(int)>& progress, Problem& problem);

}  // namespace pss
