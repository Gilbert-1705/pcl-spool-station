// Firmware updates on the station: the free app slot (Arduino Update),
// SHA-256 and the signature check (mbedTLS), and the rollback after a start
// that does not work out. The steps without hardware are core/ota.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include "core/ota.hpp"

namespace pss {

class FlashSlot : public OtaTarget {
 public:
  bool begin(std::int64_t size) override;
  bool write(const std::uint8_t* data, std::size_t len) override;
  void abort() override;
  bool finish() override;
};

// FirmwareCrypto checks with the public key built in from PSS_FIRMWARE_KEY
// (tools/firmware_key.py). A build without it takes no updates.
class FirmwareCrypto : public OtaCrypto {
 public:
  FirmwareCrypto();
  ~FirmwareCrypto() override;
  bool hasKey() const override { return hasKey_; }
  void hashStart() override;
  void hashUpdate(const std::uint8_t* data, std::size_t len) override;
  std::string hashHex() override;
  bool verify(const std::string& message, const std::string& signatureBase64) override;

 private:
  void* sha_ = nullptr;  // mbedtls_sha256_context
  void* pk_ = nullptr;   // mbedtls_pk_context
  bool hasKey_ = false;
};

// otaPendingVerify is true while this firmware runs for the first time after
// an update and has not proven itself yet.
bool otaPendingVerify();
// otaMarkValid keeps this firmware; the old slot is no longer the fallback.
void otaMarkValid();
// otaRollback goes back to the previous firmware and restarts.
void otaRollback();

}  // namespace pss
