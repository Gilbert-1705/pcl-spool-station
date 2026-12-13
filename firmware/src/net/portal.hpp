// The setup page: the station opens its own Wi-Fi and serves a form for the
// home Wi-Fi, the Prusa Connect address, the API token and how an https
// server is trusted.
#pragma once

#include <string>

#include "app/config.hpp"

namespace pss {

// portalStart opens the setup network apName, protected by apPass (WPA2,
// at least 8 characters), and serves the setup form on 192.168.4.1. saved is
// called with the new settings; the caller stores them and restarts. seen
// gives the fingerprint the https server last showed, for the form.
void portalStart(const Config& current, const std::string& apName, const std::string& apPass,
                 void (*saved)(const Config&), std::string (*seen)());
void portalLoop();
bool portalActive();

}  // namespace pss
