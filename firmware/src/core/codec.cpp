#include "core/codec.hpp"

#include <cmath>
#include <cstdio>

namespace pss {
namespace {

constexpr char kAlphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

int value(char c) {
  if (c >= 'A' && c <= 'Z') return c - 'A';
  if (c >= 'a' && c <= 'z') return c - 'a' + 26;
  if (c >= '0' && c <= '9') return c - '0' + 52;
  if (c == '+') return 62;
  if (c == '/') return 63;
  return -1;
}

}  // namespace

std::string base64Encode(const std::vector<std::uint8_t>& in) {
  std::string out;
  out.reserve((in.size() + 2) / 3 * 4);

  for (std::size_t i = 0; i < in.size(); i += 3) {
    const std::uint32_t n = static_cast<std::uint32_t>(in[i]) << 16 |
                            (i + 1 < in.size() ? static_cast<std::uint32_t>(in[i + 1]) << 8 : 0U) |
                            (i + 2 < in.size() ? static_cast<std::uint32_t>(in[i + 2]) : 0U);
    out += kAlphabet[(n >> 18) & 63];
    out += kAlphabet[(n >> 12) & 63];
    out += i + 1 < in.size() ? kAlphabet[(n >> 6) & 63] : '=';
    out += i + 2 < in.size() ? kAlphabet[n & 63] : '=';
  }

  return out;
}

bool base64Decode(const std::string& in, std::vector<std::uint8_t>& out) {
  out.clear();
  if (in.size() % 4 != 0) return false;

  for (std::size_t i = 0; i < in.size(); i += 4) {
    int v[4];
    int pad = 0;

    for (int k = 0; k < 4; ++k) {
      const char c = in[i + k];
      if (c == '=' && i + 4 == in.size() && k >= 2) {
        v[k] = 0;
        ++pad;
        continue;
      }
      if (pad > 0) return false;  // data after padding
      v[k] = value(c);
      if (v[k] < 0) return false;
    }

    const std::uint32_t n = static_cast<std::uint32_t>(v[0]) << 18 | static_cast<std::uint32_t>(v[1]) << 12 |
                            static_cast<std::uint32_t>(v[2]) << 6 | static_cast<std::uint32_t>(v[3]);
    out.push_back(static_cast<std::uint8_t>(n >> 16));
    if (pad < 2) out.push_back(static_cast<std::uint8_t>(n >> 8));
    if (pad < 1) out.push_back(static_cast<std::uint8_t>(n));
  }

  return true;
}

std::string hexUpper(const std::uint8_t* data, std::size_t len) {
  static constexpr char kHex[] = "0123456789ABCDEF";
  std::string out;
  out.reserve(len * 2);
  for (std::size_t i = 0; i < len; ++i) {
    out += kHex[data[i] >> 4];
    out += kHex[data[i] & 15];
  }
  return out;
}

std::string uidHex(const std::uint8_t lsbFirst[8]) {
  std::uint8_t msb[8];
  for (int i = 0; i < 8; ++i) msb[i] = lsbFirst[7 - i];
  return hexUpper(msb, 8);
}

std::string stationId(const std::uint8_t mac[6]) {
  std::string hex = hexUpper(mac, 6);
  for (char& c : hex) {
    if (c >= 'A' && c <= 'F') c = static_cast<char>(c - 'A' + 'a');
  }
  return "st_" + hex;
}

std::string formatGrams(float grams) {
  char buf[24];
  const float r = std::round(grams * 10.0F) / 10.0F;
  if (std::fabs(r - std::round(r)) < 0.05F) {
    std::snprintf(buf, sizeof buf, "%.0f", static_cast<double>(r));
  } else {
    std::snprintf(buf, sizeof buf, "%.1f", static_cast<double>(r));
  }
  return buf;
}

}  // namespace pss
