#include "net/portal.hpp"

#include <WebServer.h>
#include <WiFi.h>
#include <esp_random.h>

namespace pss {
namespace {

// The setup closes by itself after this time, so it is not left open.
constexpr std::uint32_t kPortalMs = 10 * 60 * 1000;

WebServer server(80);
Config held;
void (*onSaved)(const Config&) = nullptr;
std::string (*seenFp)() = nullptr;
bool active = false;
bool routed = false;       // the routes are set once, for every start
std::uint32_t openedAt = 0;
std::string formKey;       // random, in the form: only a page served here can save

std::string randomHex(int bytes) {
  static const char kHex[] = "0123456789abcdef";
  std::string out;
  for (int i = 0; i < bytes; ++i) {
    const std::uint32_t r = esp_random();
    out += kHex[r & 15U];
    out += kHex[(r >> 4U) & 15U];
  }
  return out;
}

// refused answers a request that did not come over the setup network, or
// that asked for another host (a page of another site whose name points
// here). While the setup is open the station is in no other network.
bool refused() {
  if (WiFi.getMode() == WIFI_MODE_AP && server.client().localIP() == WiFi.softAPIP() &&
      server.hostHeader() == WiFi.softAPIP().toString()) {
    return false;
  }
  server.send(403, "text/plain; charset=utf-8", "Open http://192.168.4.1 in the station's setup network.");
  return true;
}

String escape(const std::string& s) {
  String out;
  for (const char c : s) {
    switch (c) {
      case '&': out += "&amp;"; break;
      case '<': out += "&lt;"; break;
      case '>': out += "&gt;"; break;
      case '"': out += "&quot;"; break;
      default: out += c;
    }
  }
  return out;
}

void page() {
  if (refused()) return;
  const bool de = held.lang == "de";
  String html;
  html.reserve(6500);
  html += F("<!doctype html><html><head><meta charset=utf-8><meta name=viewport content='width=device-width'>"
            "<title>PCL Spool Station</title><style>body{font:16px system-ui;margin:2em auto;max-width:28em;"
            "padding:0 1em}label{display:block;margin:.8em 0 .2em}input,select{width:100%;padding:.5em;"
            "box-sizing:border-box}textarea{width:100%;height:7em;font:12px monospace;box-sizing:border-box}"
            "input[type=checkbox]{width:auto}fieldset{margin-top:1.2em}button{margin-top:1.2em;padding:.6em 1.2em}"
            "small{color:#666}</style></head>"
            "<body><h1>PCL Spool Station</h1><form method=post action=/save>");
  html += "<input type=hidden name=key value=\"" + String(formKey.c_str()) + "\">";
  html += de ? "<label>WLAN</label>" : "<label>Wi-Fi network</label>";
  html += "<input name=ssid required autocapitalize=off autocorrect=off spellcheck=false value=\"" +
          escape(held.wifiSsid) + "\">";
  html += de ? "<label>WLAN-Passwort</label>" : "<label>Wi-Fi password</label>";
  html += F("<input name=pass type=password autocomplete=off>");
  html += de ? "<small>Leer lassen, um das gespeicherte zu behalten.</small>"
             : "<small>Leave empty to keep the stored one.</small>";
  html += de ? "<label>Adresse von Prusa Connect Local</label>" : "<label>Prusa Connect Local address</label>";
  // type=url and autocapitalize=off: phone keyboards would capitalize the first letter otherwise.
  html += "<input name=server type=url required inputmode=url autocapitalize=off autocorrect=off "
          "spellcheck=false placeholder='http://192.0.2.10:8080' value=\"" +
          escape(held.server) + "\">";
  html += de ? "<label>API-Token (Umfang operate)</label>" : "<label>API token (scope operate)</label>";
  html += F("<input name=token type=password autocomplete=off>");
  html += de ? "<small>In Prusa Connect: Einstellungen, API-Zugangsdaten. Leer lassen, um das gespeicherte zu "
               "behalten; für einen anderen Server oder eine schwächere Zertifikatsprüfung neu eingeben.</small>"
             : "<small>In Prusa Connect: Settings, API credentials. Leave empty to keep the stored one; enter it again "
               "for another server or a weaker certificate check.</small>";
  // How an https:// server is trusted: a pinned certificate (default), a CA,
  // or, only when chosen, no check at all.
  const std::string seen = seenFp != nullptr ? seenFp() : std::string();
  html += de ? "<fieldset><legend>Nur bei https://</legend>" : "<fieldset><legend>Only for https://</legend>";
  html += de ? "<label>Fingerabdruck des Serverzertifikats (SHA-256)</label>"
             : "<label>Server certificate fingerprint (SHA-256)</label>";
  html += "<input name=fp autocomplete=off spellcheck=false value=\"" + escape(held.tls.fingerprint) + "\">";
  if (!seen.empty()) {
    html += de ? "<small>Zuletzt vom Server gezeigt (mit dem Zertifikat im Browser vergleichen): "
               : "<small>Last shown by the server (compare with the certificate in your browser): ";
    html += escape(seen) + "</small>";
  }
  html += de ? "<label>Oder: CA-Zertifikat (PEM)</label>" : "<label>Or: CA certificate (PEM)</label>";
  html += "<textarea name=ca spellcheck=false>" + escape(held.tls.ca) + "</textarea>";
  html += de ? "<small>Für ein Zertifikat mit Hostnamen, das diese CA ausgestellt hat.</small>"
             : "<small>For a certificate with a host name that this CA issued.</small>";
  html += String("<label><input type=checkbox name=insecure") + (held.tls.insecure ? " checked" : "") + "> ";
  html += de ? "Zertifikat nicht prüfen (verschlüsselt, aber unsicher)</label>"
             : "Do not check the certificate (encrypted, but not safe)</label>";
  html += "</fieldset>";
  html += de ? "<label>Sprache</label>" : "<label>Language</label>";
  html += "<select name=lang><option value=en" + String(de ? "" : " selected") + ">English</option>";
  html += "<option value=de" + String(de ? " selected" : "") + ">Deutsch</option>";
  if (held.lang != "en" && held.lang != "de") {
    html += "<option value=\"" + escape(held.lang) + "\" selected>" + escape(held.lang) + "</option>";
  }
  html += "</select>";
  html += de ? "<button>Speichern und neu starten</button>" : "<button>Save and restart</button>";
  html += F("</form></body></html>");
  server.sendHeader("Cache-Control", "no-store");
  server.send(200, "text/html; charset=utf-8", html);
}

void save() {
  if (refused()) return;
  if (formKey.empty() || formKey != server.arg("key").c_str()) {
    server.send(403, "text/plain; charset=utf-8",
                held.lang == "de" ? "Das Formular ist veraltet. Bitte http://192.168.4.1 neu laden."
                                  : "The form is out of date. Please load http://192.168.4.1 again.");
    return;
  }

  Config c = held;
  c.wifiSsid = server.arg("ssid").c_str();
  if (server.arg("pass").length() > 0) c.wifiPass = server.arg("pass").c_str();
  c.server = normalizeServerUrl(server.arg("server").c_str());
  const bool newToken = server.arg("token").length() > 0;
  if (newToken) c.token = server.arg("token").c_str();
  const std::string lang = server.arg("lang").c_str();
  if (validLangCode(lang) && lang != c.lang) {
    c.lang = lang;
    c.prefsPending = true;  // chosen here, so it wins on the next hello
  }

  const std::string fp = server.arg("fp").c_str();
  const std::string ca = server.arg("ca").c_str();
  c.tls.fingerprint = normalizeFingerprint(fp);
  c.tls.ca = ca;
  c.tls.insecure = server.hasArg("insecure");
  if ((!fp.empty() && c.tls.fingerprint.empty()) || (!ca.empty() && !validCaPem(ca))) {
    server.send(400, "text/plain; charset=utf-8",
                c.lang == "de" ? "Der Fingerabdruck braucht 64 Hex-Zeichen, das CA-Zertifikat das PEM-Format."
                               : "The fingerprint needs 64 hex digits, the CA certificate PEM format.");
    return;
  }

  if (c.wifiSsid.empty() || c.server.empty() || c.token.empty()) {
    server.send(400, "text/plain; charset=utf-8",
                c.lang == "de" ? "Bitte WLAN, Adresse (http:// oder https://) und Token angeben."
                                   : "Please give the Wi-Fi, the address (http:// or https://) and the token.");
    return;
  }

  if (!newToken && needsNewToken(held.server, held.tls, c.server, c.tls)) {
    server.send(400, "text/plain; charset=utf-8",
                c.lang == "de" ? "Anderer Server oder schwächere Zertifikatsprüfung: Bitte den API-Token neu eingeben."
                               : "Another server or a weaker certificate check: please enter the API token again.");
    return;
  }

  server.send(200, "text/plain; charset=utf-8", Catalog::builtin(c.lang)->tr(T::setup_saved));
  delay(300);
  if (onSaved != nullptr) onSaved(c);
}

}  // namespace

void portalStart(const Config& current, const std::string& apName, const std::string& apPass,
                 void (*saved)(const Config&), std::string (*seen)()) {
  held = current;
  onSaved = saved;
  seenFp = seen;
  formKey = randomHex(16);
  // Only the setup network: the server listens on every interface, so the
  // station leaves the home network while the setup is open. Without
  // auto-reconnect, or the Wi-Fi events would bring it back.
  WiFi.setAutoReconnect(false);
  WiFi.disconnect();
  WiFi.mode(WIFI_AP);
  WiFi.softAP(apName.c_str(), apPass.c_str());
  if (!routed) {
    server.on("/", HTTP_GET, page);
    server.on("/save", HTTP_POST, save);
    server.onNotFound(page);
    routed = true;
  }
  server.begin();
  openedAt = millis();
  active = true;
}

void portalStop() {
  if (!active) return;
  active = false;
  server.stop();
  formKey.clear();
  held = Config{};
  WiFi.mode(WIFI_STA);  // drops the setup network
  WiFi.setAutoReconnect(true);
}

void portalLoop() {
  if (active) server.handleClient();
}

bool portalExpired() { return active && millis() - openedAt >= kPortalMs; }

bool portalActive() { return active; }

}  // namespace pss
