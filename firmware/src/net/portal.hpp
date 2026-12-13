// The setup page: the station opens its own Wi-Fi and serves a form for the
// home Wi-Fi, the Prusa Connect address and the API token.
#pragma once

#include <string>

#include "app/config.hpp"

namespace pss {

// portalStart opens the access point and the form. saved is called with the
// new settings; the caller stores them and restarts.
// portalStart opens the setup network apName, protected by apPass (WPA2,
// at least 8 characters), and serves the setup form on 192.168.4.1.
void portalStart(const Config& current, const std::string& apName, const std::string& apPass,
                 void (*saved)(const Config&));
void portalLoop();
bool portalActive();

}  // namespace pss
