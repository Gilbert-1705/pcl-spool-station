#include "core/codec.hpp"

#include <cmath>
#include <cstdio>
#include <cstring>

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

int userBlocks(const std::uint8_t uidLsbFirst[8], int blocks, int blockSize) {
  constexpr std::uint8_t kNxp = 0x04;
  if (uidLsbFirst[7] == 0xE0 && uidLsbFirst[6] == kNxp && blocks == 80 && blockSize == 4) return 79;
  return blocks;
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

bool parseHttpDate(const std::string& text, std::int64_t& epoch) {
  static const char* const kMonths[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                        "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
  char wd[4] = {}, mon[4] = {}, zone[4] = {};
  int day = 0, year = 0, h = 0, m = 0, s = 0;
  if (text.size() != 29) return false;
  if (std::sscanf(text.c_str(), "%3s, %2d %3s %4d %2d:%2d:%2d %3s", wd, &day, mon, &year, &h, &m, &s, zone) != 8) {
    return false;
  }
  if (std::strcmp(zone, "GMT") != 0) return false;
  int month = -1;
  for (int i = 0; i < 12; ++i) {
    if (std::strcmp(mon, kMonths[i]) == 0) month = i + 1;
  }
  if (month < 0 || day < 1 || day > 31 || year < 1970 || h > 23 || m > 59 || s > 60) return false;
  // Days since 1970 from the civil date (Howard Hinnant's algorithm).
  const int y = year - (month <= 2 ? 1 : 0);
  const int era = y / 400;
  const int yoe = y - era * 400;
  const int doy = (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;
  const int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  const std::int64_t days = static_cast<std::int64_t>(era) * 146097 + doe - 719468;
  epoch = days * 86400 + h * 3600 + m * 60 + s;
  return true;
}

}  // namespace pss
