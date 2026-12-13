# Security notes

For reviewers of `pcl-spool-station`. What the extension and the station can reach, what they send, what they store and how inputs are checked. State: 0.2.0, not released, not tested on hardware.

## Extension

### Permissions and calls

- No `permissions`, no `needs`, no `egress`, no ports. The module makes no connection outside Prusa Connect.
- `calls: [com.github.aux.prusa3d.materials]` with `require: core-routes.call`. Every call to Materials names the person of the open request as principal, so Materials decides with that person's rights (which spools, printers and tools they may see or change). A request without a person is refused with 403 before anything is called (`internal/materials`), so no call runs with the module's own grants.
- Materials not installed, not running or not approved answers `station/MATERIALS_UNAVAILABLE`.

### Who may call the routes

The host decides before the module runs: a `GET` needs `view_resource` on the module, everything else `operate_resource`. The station uses an API token of a person with scope `operate`.

All routes are in `extension/openapi.json`. Device routes (`/device/v1/...`) are what the firmware calls; page routes (`/stations`, `/assets`, `/languages/...`, `/skins/...`) are what the page calls.

Known limits of this model (see "Open points"):

- A station proves who it is only through the token. Any person who may operate the module can call the device routes with any station id (`st_` and 12 hex digits) and so act as that station: post its state, read the spool chosen for it on the page, change its language or skin. Spools are still read and changed only as far as Materials lets that person.
- The page shows every station to every person who may view the module, with name, live weight, tag UID and the spool on it.

### Inputs

- Request bodies: `Content-Type: application/json` only (415 otherwise, so a plain form or text from another site is never read), at most 1 MiB, unknown fields ignored (newer firmware with an older module). Language and skin files at most 64 KiB.
- Station ids `^st_[0-9a-f]{12}$`, tag UIDs `^[0-9A-F]{16}$`, checked before any record is read or written. Station names 1–40 characters; firmware strings at most 40 bytes.
- Weights: finite numbers only; the remaining weight is clamped to 0 … full − empty. Empty weights from the options 0 < g < 2000.
- Tag memory: the OpenPrintTag parser limits CBOR nesting to 16 levels and checks every length against the memory it was given. A tag image is built only up to the tag's size; a plan to write it expires after 10 minutes and is used once.
- Language files: the format, a language code `^[a-z]{2,3}(-[a-z0-9]{2,8})?$`, a name of 1–40 characters, only known keys; every text must have exactly the `%s` of the English text and no other `%` directive (the station passes the texts to `snprintf`), at most 200 bytes, valid UTF-8. A file with a broken text is refused as a whole. Skin files: an id `^[a-z0-9_-]{1,32}$`, known colour names, `#RRGGBB` only.
- Answers carry `X-Content-Type-Options: nosniff` and `Cache-Control: no-store`. Files are served as `application/json`.

### Stored data (module records)

- `station/<id>`: name, language, skin, firmware string, first and last seen.
- `tag/<uid>`: the spool a tag belongs to.
- `empty/<spool>`: an empty-spool weight entered on the station.
- `lang/<code>`, `skin/<id>`: uploaded files as checked and rewritten by the module.
- No tokens, no addresses, no personal data. Spools and materials stay in Materials.

## Station (firmware)

### Network

- Talks only to the Prusa Connect Local address entered in the setup portal: `http://` or `https://`, the token as `Authorization: Bearer`.
- `https://` is trusted in one of three ways, chosen in the setup portal (stored in NVS: `tls_fp`, `tls_ca`, `tls_ins`):
  - **Pinned fingerprint** (default): the handshake accepts any certificate, then the SHA-256 of the server certificate must equal the stored fingerprint before the request (and the token) is written. Without a stored fingerprint nothing is sent; the fingerprint seen is only shown, under Settings and in the portal, for the person to compare and enter.
  - **CA certificate** (PEM, at most 3000 bytes): mbedTLS checks the chain and the host name; a failed check is reported as "certificate not trusted".
  - **No check**, only when the checkbox is ticked: encrypted, any certificate accepted (`setInsecure()`).
- The setup portal (`192.168.4.1`) runs only while the setup is incomplete or after "Setup" is chosen on the station. Its network is WPA2 with a 10-character password from the ESP32's hardware random number generator, new at every start and shown only on the station's screen. The form never shows the stored Wi-Fi password or token; empty fields keep them. Values are HTML-escaped.
- No other services: no web server outside the portal, no OTA, no mDNS.

### Stored data

- NVS namespace `pss`: Wi-Fi name and password, server address, token, how the server is trusted (fingerprint, CA certificate, no-check flag), module namespace, language, skin, scale calibration. **Not encrypted** (no flash encryption): whoever has the station can read the token.
- LittleFS on the `spiffs` partition: language and skin files from the extension, with their revision. Names are checked against the same patterns as above before a path is built; files over 64 KiB are not read.

### Parsing on the station

- JSON with ArduinoJson; tag memory and texts with length checks. A language text with other placeholders than the English one is dropped and the English text is used.

## Build and supply chain

- Prusa Connect Local is cloned at `CORE_COMMIT` (`v0.1.0-beta.3`) and refused unless it is `CORE_SHA` (`extension/Makefile`).
- The page's dependencies are pinned in `extension/ui/pnpm-lock.yaml` (frozen installs, transitive dependencies only from the registry, new versions only after seven days).
- The NFC library (STMicroelectronics/ELECHOUSE, licence SLA0052) is cloned at a fixed commit by `firmware/tools/fetch_nfc.py` and is not in the repository. PlatformIO libraries are pinned to versions in `firmware/platformio.ini`; PlatformIO itself is pinned in CI. The fonts are converted with `lv_font_conv@1.5.2` from LVGL v8.3.11's font files, fetched at build time.
- GitHub Actions are pinned to commit SHAs. CI: tests and builds, Gitleaks, Trivy, Semgrep, CodeQL (Go, Actions), and a check that commit messages carry no session links.

## Open points

| Point | Risk | Plan |
|---|---|---|
| "Do not check the certificate" can still be chosen | With it, a machine in the network that can redirect the station's traffic gets the token | Off by default; the portal and the README call it unsafe |
| Token in NVS without flash encryption | Someone with the station in hand reads the token | Use a token for the station only, revoke it when lost; flash encryption later |
| Any person who may operate the module can act as any station | Within an organization: change another station's state, prefs or read its selected spool; no access to spools beyond Materials' own checks | Pair each station with the module (a secret per station) |
| No limit on the number of station records | A person who may operate the module can fill the module's records | Limit stations per module, remove stations not seen for a long time |
| Not tested on hardware or a live Prusa Connect Local | Behaviour on the device is unverified | Hardware test before the first release |
