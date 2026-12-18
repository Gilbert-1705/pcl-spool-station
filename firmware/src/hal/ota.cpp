#include "hal/ota.hpp"

#include <Arduino.h>
#include <Update.h>
#include <esp_ota_ops.h>
#include <mbedtls/base64.h>
#include <mbedtls/pk.h>
#include <mbedtls/sha256.h>
#include <mbedtls/sha512.h>

#include <cstdio>
#include <vector>

// This firmware decides itself when a new image is good (otaMarkValid), not
// the Arduino core at the first start. Until then the bootloader goes back to
// the old slot after a reset.
extern "C" bool verifyRollbackLater() { return true; }

namespace pss {

bool FlashSlot::begin(std::int64_t size) {
  if (!Update.begin(static_cast<size_t>(size), U_FLASH)) {
    Serial.printf("[ota] begin failed: %s\n", Update.errorString());
    return false;
  }
  return true;
}

bool FlashSlot::write(const std::uint8_t* data, std::size_t len) {
  const size_t n = Update.write(const_cast<std::uint8_t*>(data), len);
  if (n != len) {
    Serial.printf("[ota] write failed: %s\n", Update.errorString());
    return false;
  }
  return true;
}

void FlashSlot::abort() {
  if (Update.isRunning()) Update.abort();
}

bool FlashSlot::finish() {
  // end() sets the slot as the one to boot; it checks the image as well.
  if (!Update.end()) {
    Serial.printf("[ota] end failed: %s\n", Update.errorString());
    return false;
  }
  return true;
}

FirmwareCrypto::FirmwareCrypto() {
  auto* sha = new mbedtls_sha256_context;
  mbedtls_sha256_init(sha);
  sha_ = sha;
  auto* pk = new mbedtls_pk_context;
  mbedtls_pk_init(pk);
  pk_ = pk;
#ifdef PSS_FIRMWARE_KEY
  // The key is base64 of a DER SubjectPublicKeyInfo, as sign_firmware.py prints it.
  static const char kKey[] = PSS_FIRMWARE_KEY;
  std::vector<unsigned char> der(sizeof kKey);
  size_t len = 0;
  if (mbedtls_base64_decode(der.data(), der.size(), &len, reinterpret_cast<const unsigned char*>(kKey),
                            sizeof kKey - 1) == 0 &&
      mbedtls_pk_parse_public_key(pk, der.data(), len) == 0 && mbedtls_pk_can_do(pk, MBEDTLS_PK_ECDSA) &&
      mbedtls_pk_ec(*pk)->grp.id == MBEDTLS_ECP_DP_SECP384R1) {
    hasKey_ = true;
  } else {
    Serial.println("[ota] the built-in firmware key is unreadable: no updates");
  }
#endif
}

FirmwareCrypto::~FirmwareCrypto() {
  mbedtls_sha256_free(static_cast<mbedtls_sha256_context*>(sha_));
  delete static_cast<mbedtls_sha256_context*>(sha_);
  mbedtls_pk_free(static_cast<mbedtls_pk_context*>(pk_));
  delete static_cast<mbedtls_pk_context*>(pk_);
}

void FirmwareCrypto::hashStart() { mbedtls_sha256_starts_ret(static_cast<mbedtls_sha256_context*>(sha_), 0); }

void FirmwareCrypto::hashUpdate(const std::uint8_t* data, std::size_t len) {
  mbedtls_sha256_update_ret(static_cast<mbedtls_sha256_context*>(sha_), data, len);
}

std::string FirmwareCrypto::hashHex() {
  unsigned char sum[32];
  mbedtls_sha256_finish_ret(static_cast<mbedtls_sha256_context*>(sha_), sum);
  char hex[65];
  for (int i = 0; i < 32; ++i) std::snprintf(hex + 2 * i, 3, "%02x", sum[i]);
  return std::string(hex, 64);
}

bool FirmwareCrypto::verify(const std::string& message, const std::string& signatureBase64) {
  if (!hasKey_) return false;
  unsigned char sig[128];
  size_t sigLen = 0;
  if (mbedtls_base64_decode(sig, sizeof sig, &sigLen, reinterpret_cast<const unsigned char*>(signatureBase64.data()),
                            signatureBase64.size()) != 0) {
    return false;
  }
  // ECDSA P-384 with SHA-384 over the signed text (tools/sign_firmware.py).
  unsigned char digest[48];
  mbedtls_sha512_ret(reinterpret_cast<const unsigned char*>(message.data()), message.size(), digest, 1);
  return mbedtls_pk_verify(static_cast<mbedtls_pk_context*>(pk_), MBEDTLS_MD_SHA384, digest, sizeof digest, sig,
                           sigLen) == 0;
}

bool otaPendingVerify() {
  esp_ota_img_states_t state;
  const esp_partition_t* running = esp_ota_get_running_partition();
  return running != nullptr && esp_ota_get_state_partition(running, &state) == ESP_OK &&
         state == ESP_OTA_IMG_PENDING_VERIFY;
}

void otaMarkValid() {
  if (esp_ota_mark_app_valid_cancel_rollback() == ESP_OK) Serial.println("[ota] this firmware is kept");
}

void otaRollback() {
  Serial.println("[ota] going back to the previous firmware");
  esp_ota_mark_app_invalid_rollback_and_reboot();
}

}  // namespace pss
