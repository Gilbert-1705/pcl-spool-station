// The NFC-V (ISO 15693) reader: finds a tag, reads its whole user memory,
// notices when it leaves, and writes blocks for the Flow.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "core/flow.hpp"

namespace pss {

class NfcReader : public TagIo {
 public:
  bool begin();

  enum class Event : std::uint8_t { none, arrived, left };

  // poll runs the reader for a moment and says whether a tag arrived or
  // left. After `arrived`, uid() and memory() hold the tag.
  Event poll(std::uint32_t nowMs);

  [[nodiscard]] bool present() const { return present_; }
  [[nodiscard]] const std::string& uid() const { return uidHex_; }
  [[nodiscard]] const std::vector<std::uint8_t>& memory() const { return memory_; }

  // TagIo, for the tag in the field.
  bool writeBlock(int block, const std::uint8_t* data, int len) override;
  bool readMemory(std::vector<std::uint8_t>& out) override;

  // hold keeps the reader on the current tag (no presence checks that could
  // drop it) while the Flow writes.
  void hold(bool on) { held_ = on; }

 private:
  bool readAll(std::vector<std::uint8_t>& out);
  bool learnSize();
  void restart();

  bool ready_ = false;
  bool present_ = false;
  bool held_ = false;
  std::uint8_t uid_[8] = {};  // as the tag sends it, least significant first
  std::string uidHex_;
  std::vector<std::uint8_t> memory_;
  int blocks_ = 80;
  int blockSize_ = 4;
  std::uint32_t lastCheck_ = 0;
  int misses_ = 0;
};

}  // namespace pss
