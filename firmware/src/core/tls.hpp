// How the station trusts the server behind an https:// address. Pure helpers,
// so they are tested natively; the connection itself is in net/pcl_client.
#pragma once

#include <cstdint>
#include <string>

namespace pss {

// TlsTrust is what the setup stores. With none of the three set, an https
// server is refused (and its fingerprint shown, so it can be pinned).
struct TlsTrust {
  std::string fingerprint;  // SHA-256 of the server certificate, 64 lowercase hex digits
  std::string ca;           // a CA certificate in PEM that signed the server certificate
  bool insecure = false;    // accept any certificate (encrypted, but not checked)
};

constexpr std::size_t kMaxCaPem = 3000;

// normalizeFingerprint accepts 64 hex digits with or without colons or
// spaces, in either case. It returns them as lowercase hex, or "" when the
// input is not a SHA-256 fingerprint.
std::string normalizeFingerprint(const std::string& in);

// formatFingerprint writes 32 bytes as AB:CD:... (uppercase, with colons),
// the way browsers show it.
std::string formatFingerprint(const std::uint8_t sha256[32]);

// sameFingerprint compares a normalized fingerprint with 32 bytes.
bool sameFingerprint(const std::string& normalized, const std::uint8_t sha256[32]);

// validCaPem reports whether s looks like one or more PEM certificates and
// fits the store.
bool validCaPem(const std::string& s);

// normalizeServerUrl tidies the server address as typed: surrounding spaces
// and trailing slashes go, scheme and host are lowercased (both are case
// insensitive; a phone keyboard often capitalizes the first letter). The path
// keeps its case. It returns "" when the address is not http:// or https://.
std::string normalizeServerUrl(const std::string& in);

// Endpoint is the host and port of an http(s) URL.
struct Endpoint {
  std::string host;
  std::uint16_t port = 0;
  bool https = false;
};

// splitUrl reads scheme, host and port of url ("https://host[:port]/...").
// Bracketed IPv6 hosts are refused.
bool splitUrl(const std::string& url, Endpoint& out);

// needsNewToken tells whether the setup must ask for the API token again
// instead of keeping the stored one, so that a stored token only goes to the
// server it was entered for, checked as strictly as before. True when scheme,
// host or port of the server change, when "do not check" is newly chosen, or
// when a stored fingerprint or CA is taken away. Another fingerprint or CA in
// its place (the server's certificate changed) keeps the token, as does
// adding one. Without a stored server there is nothing to protect. Both
// addresses are as normalizeServerUrl returns them.
bool needsNewToken(const std::string& oldServer, const TlsTrust& oldTls, const std::string& newServer,
                   const TlsTrust& newTls);

// failureDetail says where a request got no answer, for the screen and the
// log. ipPort is the server's address and port. httpError is HTTPClient's
// negative code (0 when there was none) with its text; tlsError is
// WiFiClientSecure::lastError (0 when there was none) with mbedTLS' text.
//
// arduino-esp32 reports a TCP connection that does not come about, or a
// handshake that times out, as -1, which mbedTLS names "Generic error"; that
// is no TLS problem, so it reads "no connection to <ipPort>", as does
// HTTPClient's "connection refused" (-1) without a TLS error. A real TLS
// error (below -1) is named as such.
std::string failureDetail(const std::string& ipPort, int httpError, const std::string& httpText, int tlsError,
                          const std::string& tlsText);

}  // namespace pss
