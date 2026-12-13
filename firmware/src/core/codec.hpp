// Small encodings the station needs: base64 for tag memory on the wire, hex
// for tag UIDs, and the station id derived from the chip's MAC address.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace pss {

std::string base64Encode(const std::vector<std::uint8_t>& in);

// base64Decode returns false for input that is not padded standard base64.
bool base64Decode(const std::string& in, std::vector<std::uint8_t>& out);

// hexUpper writes bytes as upper-case hex, in the order given.
std::string hexUpper(const std::uint8_t* data, std::size_t len);

// uidHex writes an NFC-V UID as the device API wants it: most significant
// byte (0xE0) first. The reader hands the UID over least significant first.
std::string uidHex(const std::uint8_t lsbFirst[8]);

// stationId is "st_" and the 12 hex digits of the MAC address.
std::string stationId(const std::uint8_t mac[6]);

// formatGrams writes grams with at most one decimal and no trailing ".0".
std::string formatGrams(float grams);

// parseHttpDate reads an HTTP Date header ("Sun, 13 Dec 2026 21:34:05 GMT",
// RFC 9110 IMF-fixdate) as seconds since 1970 UTC. It refuses anything else.
bool parseHttpDate(const std::string& text, std::int64_t& epoch);

}  // namespace pss
