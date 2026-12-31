#include "core/tls.hpp"

#include <cstdio>

namespace pss {
namespace {

int hexValue(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

}  // namespace

std::string normalizeFingerprint(const std::string& in) {
  std::string out;
  for (const char c : in) {
    if (c == ':' || c == ' ') continue;
    const int v = hexValue(c);
    if (v < 0) return "";
    out += "0123456789abcdef"[v];
  }
  return out.size() == 64 ? out : "";
}

std::string formatFingerprint(const std::uint8_t sha256[32]) {
  std::string out;
  char part[4];
  for (int i = 0; i < 32; ++i) {
    std::snprintf(part, sizeof(part), i == 0 ? "%02X" : ":%02X", sha256[i]);
    out += part;
  }
  return out;
}

bool sameFingerprint(const std::string& normalized, const std::uint8_t sha256[32]) {
  if (normalized.size() != 64) return false;
  for (int i = 0; i < 32; ++i) {
    const int hi = hexValue(normalized[2 * i]);
    const int lo = hexValue(normalized[2 * i + 1]);
    if (hi < 0 || lo < 0 || ((hi << 4) | lo) != sha256[i]) return false;
  }
  return true;
}

bool validCaPem(const std::string& s) {
  if (s.size() > kMaxCaPem) return false;
  const std::size_t begin = s.find("-----BEGIN CERTIFICATE-----");
  const std::size_t end = s.find("-----END CERTIFICATE-----");
  return begin != std::string::npos && end != std::string::npos && begin < end;
}

std::string normalizeServerUrl(const std::string& in) {
  const std::size_t first = in.find_first_not_of(" \t\r\n");
  if (first == std::string::npos) return "";
  const std::size_t last = in.find_last_not_of(" \t\r\n");
  std::string s = in.substr(first, last - first + 1);

  const std::size_t sep = s.find("://");
  if (sep == std::string::npos) return "";
  const std::size_t pathAt = s.find('/', sep + 3);
  const std::size_t lowerTo = pathAt == std::string::npos ? s.size() : pathAt;
  for (std::size_t i = 0; i < lowerTo; ++i) {
    if (s[i] >= 'A' && s[i] <= 'Z') s[i] = static_cast<char>(s[i] - 'A' + 'a');
  }
  if (s.rfind("https://", 0) != 0 && s.rfind("http://", 0) != 0) return "";
  while (s.size() > sep + 3 && s.back() == '/') s.pop_back();
  return s;
}

bool splitUrl(const std::string& url, Endpoint& out) {
  std::size_t at = 0;
  if (url.rfind("https://", 0) == 0) {
    out.https = true;
    out.port = 443;
    at = 8;
  } else if (url.rfind("http://", 0) == 0) {
    out.https = false;
    out.port = 80;
    at = 7;
  } else {
    return false;
  }

  const std::size_t slash = url.find('/', at);
  const std::string authority = url.substr(at, slash == std::string::npos ? std::string::npos : slash - at);
  if (authority.empty() || authority.find('[') != std::string::npos || authority.find('@') != std::string::npos) {
    return false;
  }

  const std::size_t colon = authority.find(':');
  out.host = authority.substr(0, colon);
  if (out.host.empty()) return false;
  if (colon != std::string::npos) {
    const std::string digits = authority.substr(colon + 1);
    if (digits.empty() || digits.size() > 5) return false;
    unsigned long port = 0;
    for (const char c : digits) {
      if (c < '0' || c > '9') return false;
      port = port * 10 + static_cast<unsigned long>(c - '0');
    }
    if (port == 0 || port > 65535) return false;
    out.port = static_cast<std::uint16_t>(port);
  }
  return true;
}

bool needsNewToken(const std::string& oldServer, const TlsTrust& oldTls, const std::string& newServer,
                   const TlsTrust& newTls) {
  if (oldServer.empty()) return false;
  Endpoint was;
  Endpoint is;
  // An address that cannot be read counts as another one.
  if (!splitUrl(oldServer, was) || !splitUrl(newServer, is)) return true;
  if (was.https != is.https || was.host != is.host || was.port != is.port) return true;
  if (!is.https) return false;  // the trust settings have no effect
  if (newTls.insecure) return !oldTls.insecure;
  if (!oldTls.fingerprint.empty() && newTls.fingerprint.empty()) return true;
  return !oldTls.ca.empty() && newTls.ca.empty();
}

std::string failureDetail(const std::string& ipPort, int httpError, const std::string& httpText, int tlsError,
                          const std::string& tlsText) {
  constexpr int kNoTcp = -1;  // ssl_client: socket, connect or handshake timeout; HTTPClient: connection refused
  if (tlsError < kNoTcp) return ipPort + ", TLS " + tlsText;
  if (tlsError == kNoTcp || httpError == kNoTcp || (httpError == 0 && tlsError == 0)) return "no connection to " + ipPort;
  return ipPort + ", " + httpText;
}

}  // namespace pss
