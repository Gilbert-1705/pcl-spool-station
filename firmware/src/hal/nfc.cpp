#include "hal/nfc.hpp"

#include <Arduino.h>
#include <Wire.h>
#include <rfal_nfc.h>
#include <rfal_nfcv.h>
#include <rfal_rfst25r3916.h>

#include <cstring>

#include "core/codec.hpp"
#include "hal/board.hpp"

namespace pss {
namespace {

// The M5Stack Unit NFC brings no interrupt line out: the driver polls its
// interrupt register over I2C (int_pin -1).
RfalRfST25R3916Class chip(&Wire1, -1);
RfalNfcClass nfc(&chip);
rfalNfcDiscoverParam discovery{};

void onState(rfalNfcState) {}

constexpr std::uint8_t kFlags = static_cast<std::uint8_t>(RFAL_NFCV_REQ_FLAG_DEFAULT);
constexpr std::uint32_t kCheckEveryMs = 400;
constexpr int kMissesToLeave = 2;
constexpr int kChunk = 8;  // blocks per READ MULTIPLE BLOCKS

}  // namespace

bool NfcReader::begin() {
  if (!Wire1.begin(board::nfc_sda, board::nfc_scl, board::nfc_i2c_hz)) return false;
  Wire1.setTimeOut(50);

  Wire1.beginTransmission(board::nfc_addr);
  if (Wire1.endTransmission() != 0) {
    Serial.println("[nfc] nothing answers at 0x50");
    return false;
  }

  const ReturnCode init = nfc.rfalNfcInitialize();
  if (init != ERR_NONE) {
    Serial.printf("[nfc] driver start failed (%d)\n", static_cast<int>(init));
    return false;
  }

  discovery.compMode = RFAL_COMPLIANCE_MODE_NFC;
  discovery.techs2Find = static_cast<std::uint16_t>(RFAL_NFC_POLL_TECH_V);
  discovery.totalDuration = 300;
  discovery.devLimit = 1;
  discovery.nfcfBR = RFAL_BR_212;
  discovery.ap2pBR = RFAL_BR_424;
  discovery.notifyCb = onState;

  const ReturnCode discover = nfc.rfalNfcDiscover(&discovery);
  if (discover != ERR_NONE) Serial.printf("[nfc] discovery did not start (%d)\n", static_cast<int>(discover));
  ready_ = discover == ERR_NONE;
  return ready_;
}

void NfcReader::restart() {
  nfc.rfalNfcDeactivate(true);  // back to discovery
  present_ = false;
  misses_ = 0;
}

bool NfcReader::learnSize() {
  std::uint8_t rx[32] = {};
  std::uint16_t len = 0;
  if (nfc.rfalNfcvPollerGetSystemInformation(kFlags, uid_, rx, sizeof rx, &len) != ERR_NONE || len < 10) {
    return false;
  }
  // flags, info flags, UID[8], then DSFID, AFI and memory size when present.
  const std::uint8_t info = rx[1];
  int at = 10;
  if (info & 0x01) ++at;
  if (info & 0x02) ++at;
  if ((info & 0x04) == 0 || at + 1 >= len) return false;
  const int reported = rx[at] + 1;
  blockSize_ = (rx[at + 1] & 0x1F) + 1;
  // An ICODE SLIX2 counts its counter block among its blocks; it holds no
  // user data and refuses writes (codec userBlocks).
  blocks_ = userBlocks(uid_, reported, blockSize_);
  if (blocks_ != reported) Serial.printf("[nfc] %d blocks, the last is a counter: %d for data\n", reported, blocks_);
  if (blocks_ > 256) blocks_ = 256;  // single-byte block numbers only
  return true;
}

bool NfcReader::readAll(std::vector<std::uint8_t>& out) {
  out.assign(static_cast<std::size_t>(blocks_ * blockSize_), 0);
  std::uint8_t rx[1 + kChunk * RFAL_NFCV_MAX_BLOCK_LEN + 2] = {};

  for (int first = 0; first < blocks_;) {
    const int n = blocks_ - first < kChunk ? blocks_ - first : kChunk;
    std::uint16_t len = 0;
    ReturnCode err = nfc.rfalNfcvPollerReadMultipleBlocks(kFlags, uid_, static_cast<std::uint8_t>(first),
                                                          static_cast<std::uint8_t>(n - 1),  // ISO 15693: count - 1
                                                          rx, sizeof rx, &len);
    if (err == ERR_NONE && len >= 1 + n * blockSize_) {
      std::memcpy(&out[static_cast<std::size_t>(first * blockSize_)], &rx[1], static_cast<std::size_t>(n * blockSize_));
      first += n;
      continue;
    }

    // Some tags refuse multi-block reads: fall back to one block at a time.
    for (int b = first; b < first + n; ++b) {
      std::uint8_t one[1 + RFAL_NFCV_MAX_BLOCK_LEN + 2] = {};
      len = 0;
      if (nfc.rfalNfcvPollerReadSingleBlock(kFlags, uid_, static_cast<std::uint8_t>(b), one, sizeof one, &len) !=
              ERR_NONE ||
          len < 1 + blockSize_) {
        return false;
      }
      std::memcpy(&out[static_cast<std::size_t>(b * blockSize_)], &one[1], static_cast<std::size_t>(blockSize_));
    }
    first += n;
  }
  return true;
}

NfcReader::Event NfcReader::poll(std::uint32_t nowMs) {
  if (!ready_) return Event::none;

  nfc.rfalNfcWorker();

  if (!present_) {
    if (!rfalNfcIsDevActivated(nfc.rfalNfcGetState())) return Event::none;

    rfalNfcDevice* dev = nullptr;
    if (nfc.rfalNfcGetActiveDevice(&dev) != ERR_NONE || dev == nullptr || dev->type != RFAL_NFC_LISTEN_TYPE_NFCV) {
      restart();
      return Event::none;
    }

    std::memcpy(uid_, dev->dev.nfcv.InvRes.UID, sizeof uid_);
    uidHex_ = uidHex(uid_);
    blocks_ = 80;
    blockSize_ = 4;
    learnSize();

    // A tag pulled away mid-read reads again on the next attempt.
    bool ok = false;
    for (int attempt = 0; attempt < 3 && !ok; ++attempt) ok = readAll(memory_);
    if (!ok) {
      restart();
      return Event::none;
    }

    present_ = true;
    misses_ = 0;
    lastCheck_ = nowMs;
    return Event::arrived;
  }

  if (held_ || nowMs - lastCheck_ < kCheckEveryMs) return Event::none;
  lastCheck_ = nowMs;

  std::uint8_t one[1 + RFAL_NFCV_MAX_BLOCK_LEN + 2] = {};
  std::uint16_t len = 0;
  if (nfc.rfalNfcvPollerReadSingleBlock(kFlags, uid_, 0, one, sizeof one, &len) == ERR_NONE) {
    misses_ = 0;
    return Event::none;
  }

  if (++misses_ < kMissesToLeave) return Event::none;
  restart();
  return Event::left;
}

// whyNot names an RFAL result for the log; the tag's own error codes arrive
// mapped (a locked block comes back as "refused").
static const char* whyNot(ReturnCode r) {
  switch (r) {
    case ERR_TIMEOUT: return "no answer";
    case ERR_REQUEST: return "refused by the tag (locked block?)";
    case ERR_WRITE: return "the tag could not write";
    case ERR_NOTSUPP: return "command not supported";
    case ERR_PROTO: return "protocol error";
    case ERR_CRC: return "CRC error";
    case ERR_FRAMING: return "framing error";
    case ERR_RF_COLLISION: return "collision";
    default: return "error";
  }
}

bool NfcReader::writeBlock(int block, const std::uint8_t* data, int len) {
  if (!present_ || block < 0 || block >= blocks_ || len != blockSize_) {
    Serial.printf("[nfc] write block %d refused here (tag %s, %d blocks of %d bytes)\n", block,
                  present_ ? "present" : "gone", blocks_, blockSize_);
    return false;
  }
  const ReturnCode r = nfc.rfalNfcvPollerWriteSingleBlock(kFlags, uid_, static_cast<std::uint8_t>(block), data,
                                                          static_cast<std::uint8_t>(len));
  if (r != ERR_NONE) Serial.printf("[nfc] write block %d failed: %d, %s\n", block, static_cast<int>(r), whyNot(r));
  return r == ERR_NONE;
}

bool NfcReader::readMemory(std::vector<std::uint8_t>& out) {
  if (!present_) return false;
  for (int attempt = 0; attempt < 3; ++attempt) {
    if (readAll(out)) {
      memory_ = out;
      return true;
    }
  }
  Serial.println("[nfc] reading the tag back failed three times");
  return false;
}

}  // namespace pss
