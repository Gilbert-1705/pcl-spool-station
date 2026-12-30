# Security notes

For reviewers of `pcl-spool-station`. What the extension and the station can reach, what they send, what they store and how inputs are checked. State: 0.2.6. First released as 0.2.3; the firmware is tested on the station hardware.

## Extension

### Permissions and calls

- No `permissions`, no `egress`, no ports. The module makes no connection outside Prusa Connect.
- `needs: data: true` and one staged route, `PUT /stations/{id}/firmware` (up to 8 MiB): the operator approves both at install. They are only for firmware images (see "Firmware updates" below). Without them the extension runs as before and refuses uploads with `station/FIRMWARE_UNAVAILABLE`.
- `calls: [com.github.aux.prusa3d.materials]` with `require: core-routes.call`. Every call to Materials names the person of the open request as principal, so Materials decides with that person's rights (which spools, printers and tools they may see or change). A request without a person is refused with 403 before anything is called (`internal/materials`), so no call runs with the module's own grants.
- Materials not installed, not running or not approved answers `station/MATERIALS_UNAVAILABLE`.

### Who may call the routes

The host decides before the module runs: a `GET` needs `view_resource` on the module, everything else `operate_resource`. The station uses an API token of a person with scope `operate`.

On top of that the module refuses every request that names no person, on every route, with 403 `station/NO_PERSON` (`needPerson` in `internal/station/service.go`). The host passes the person for every signed-in person and every token, so such a request did not come through its checks.

Who may do what, beyond the host's check:

| Routes | Who |
|---|---|
| Change a station: `PATCH /stations/{id}` (name, language, skin), `POST`/`DELETE /stations/{id}/select` | The person who paired it. A station that is not paired, or was paired before pairings named a person, by anyone who operates the module, as anyone may pair it |
| `DELETE /stations/{id}/pair`, `PUT`/`DELETE /stations/{id}/firmware` | The person who paired it (firmware: nobody when the pairing names no person) |
| `DELETE /stations/{id}` (a station that waits to be paired; a paired one is refused with 409) | Anyone who operates the module, as anyone may pair it |
| `POST /stations/{id}/pair` | Anyone who operates the module and sees the code on the station's screen |
| Shared files: `PUT`/`DELETE /languages/{code}`, `PUT`/`DELETE /skins/{id}`, `DELETE /empty-weights/{id}` | Anyone who operates the module. They belong to all stations on purpose, like settings of the module; nobody owns them. The extension cannot tell administrators from other people (the host passes only the person), so it cannot narrow this further. A language file is checked text by text (see "Inputs") and cannot do more than change the texts the stations show |
| Device routes that name a station (`hello`, `state`, tags, `PATCH /device/v1/station`, empty weights, firmware chunks and results) | Whoever holds the station's pairing key, with the token of any person who operates the module. The key proves the station; the token says whose rights apply in Materials. The token is not bound to the person who paired the station: the person who sets the station up enters the token, and that may be someone else |
| Device routes that only read or change Materials as the person (`materials`, `spools`, `printers`, `assets`, `languages/{code}`, `skins/{id}`, weigh, create, assign) | Any person who operates the module, without a station key: they return or change only what that person may see or change in Materials. Languages and skins hold no personal data |

The page shows a station paired by someone else with `by_other` and hides its controls.

All routes are in `extension/openapi.json`. Device routes (`/device/v1/...`) are what the firmware calls; page routes (`/stations`, `/assets`, `/languages/...`, `/skins/...`) are what the page calls.

Known limits of this model (see "Open points"):

- A station proves who it is with a pairing key (see "Pairing" below), on top of the token. Without the key nobody can post a station's state, read the spool chosen for it on the page, change its language or skin, or write tag links in its name. Routes that only read or change Materials as the person (materials, spools, printers, assign) need no key: Materials checks the person's rights there.
- The page shows every station to every person who may view the module, with name, live weight, tag UID and the spool on it.

### Pairing

- The station makes a random 32-byte key once (`esp_fill_random`) and sends it, as 64 hex digits, in the JSON body of every request that names the station. PCL passes no custom request headers to a module, so the body is the only place; it is protected by TLS like the token.
- The module stores only the key's SHA-256 under `pair/<id>`, with the time and the person who paired. The comparison is constant-time.
- An unpaired station sends a 6-digit code it shows on its screen; the request is kept in memory for ten minutes. A person enters the code on the page. Five wrong codes drop the request and block pairing that station for ten minutes; the code guessed at is not taken again, the station shows a new one. That leaves an attacker five guesses per ten minutes against a million codes.
- Only the person who paired a station can unpair it, rename it, change its look or its selection, or update its firmware. A station that finds itself unpaired makes a new key before it asks again.
- Only a missing `pair/<id>` record means "not paired". When the store does not answer or the record is damaged, every request that depends on the pairing is refused with 503 `station/STORE_UNAVAILABLE`, nothing is changed or removed, and the station keeps its key. The page shows such a station as "pairing unknown".
- Station records of unpaired stations can still be created by anyone who operates the module (see "Open points").

### Inputs

- Request bodies: `Content-Type: application/json` only (415 otherwise, so a plain form or text from another site is never read), at most 1 MiB, unknown fields ignored (newer firmware with an older module). Language and skin files at most 64 KiB.
- Station ids `^st_[0-9a-f]{12}$`, tag UIDs `^[0-9A-F]{16}$`, checked before any record is read or written. Station names 1–40 characters; firmware strings at most 40 bytes.
- Weights: finite numbers within limits: live gross held to −2000 … 20000 g (refused beyond ±1000000), booked gross 0 … 20000 g, empty 0 < g ≤ 2000 (saved empty weights 5 … 2000), full 0 … 20000 g, location 0 … 2³¹−1; the remaining weight is clamped to 0 … full − empty. See `docs/device-api.md`.
- Tag memory: the OpenPrintTag parser limits CBOR nesting to 16 levels and checks every length against the memory it was given. A tag image is built only up to the tag's size; a plan to write it expires after 10 minutes and is used once.
- Language files: the format, a language code `^[a-z]{2,3}(-[a-z0-9]{2,8})?$`, a name of 1–40 characters, only known keys; every text must have exactly the `%s` of the English text and no other `%` directive (the station passes the texts to `snprintf`), at most 200 bytes, valid UTF-8. A file with a broken text is refused as a whole. Skin files: an id `^[a-z0-9_-]{1,32}$`, known colour names, `#RRGGBB` only.
- Tag memory sent by a station (`POST /device/v1/tags/read`) is parsed by `internal/opt`. Every length and offset in it is checked against the memory before it is used: a crafted tag is answered with an error, never a panic. `internal/opt` has fuzz tests for the tag parser and the CBOR decoder (`go test -fuzz`).
- The spool or material chosen on the page for a station (`POST /stations/{id}/select`) is looked up in Materials as the person choosing before it is stored: the station opens it and, with "Save weight by itself", books weights to it. A choice the person cannot see is refused like Materials refuses it.
- At most 16 stations wait to be paired. `hello` from a station the module does not list yet is answered `429 station/TOO_MANY_STATIONS` while 16 wait; a waiting station not heard from for a day is forgotten when room is needed, and anyone who operates the module can remove a waiting station on the page.
- Answers carry `X-Content-Type-Options: nosniff` and `Cache-Control: no-store`. Files are served as `application/json`.

### Stored data (module records)

The records live in the server's record store (`resources.db`). The manifest requires `core-state.get/put/list/delete`, so the server does not start the module without a record backend. A store that fails later answers `station/STORE_UNAVAILABLE` (503) without the host's error text.


- `station/<id>`: name, language, skin, firmware string, first and last seen.
- `pair/<id>`: SHA-256 of the station's key, when and by whom it was paired.
- `tag/<uid>`: the spool a tag belongs to.
- `empty/<spool>`: an empty-spool weight entered on the station.
- `lang/<code>`, `skin/<id>`: uploaded files as checked and rewritten by the module.
- `empty-weights`: empty spools weighed on a station, with name, grams, station, person and time (at most 30). Every person who operates the module may delete any of them, as with uploaded languages and skins: they are shared by all stations on purpose.
- `fw/<sha256>`, `fwoffer/<id>`, `fwresult/<id>`: firmware images (header and signature), the image offered to a station, the last result a station reported.
- No tokens, no addresses, no personal data. Spools and materials stay in Materials.

### Firmware updates

- Only the person who paired a station may upload an image for it or withdraw the offer; the check is the same as for unpairing, but an empty `paired_by` allows nobody.
- An upload is one file made by `firmware/tools/sign_firmware.py`: a header with version, size, SHA-256 and an ECDSA P-384 signature (SHA-384 over the signed text), then the image. The signature covers `pcl-spool-station firmware v1`, the version, the size and the SHA-256, so a signed image cannot be offered under another version.
- The module checks the header, the signature against the option `firmware_public_key` (no key: no uploads), the size (at most 4 MiB, one app slot), the SHA-256 and the first byte of an ESP32 app image before it keeps anything. A refused upload leaves no file.
- Images live in the data directory under their SHA-256 and are removed once no station is offered them. A station fetches only the image offered to it, with its key, in chunks of 256 KiB (the host carries at most 1 MiB per answer).
- The station checks the image again before it boots it: it writes the chunks to the free app slot (Arduino `Update`), hashes them while they come, and only when SHA-256 and the ECDSA signature (mbedTLS, the public key built into the firmware) match does it mark the slot to boot (`Update.end()`). Anything else aborts the slot; the running firmware stays. The station takes only a version newer than its own and only after a tap on its screen.
- The public key comes into the build from `PSS_FIRMWARE_KEY_FILE` or `~/firmware-signing.pub` (`firmware/tools/firmware_key.py`); it is not in the repository, so a build from the public sources does not trust the maintainer's key. A build without a key refuses every update. The script refuses anything that is not a 120-byte P-384 public key, so a private key is never built in.
- Rollback: the bootloader's app rollback is on. A new image runs as "pending" until its first answer from the server (network, TLS and pairing key work), then it is kept. Without that answer within 180 s, or after a crash before it, the bootloader starts the previous firmware, which reports `rolled_back`. The version being installed is kept in NVS (`pss-ota/pending`) only to report the outcome.
- No secure boot and no flash encryption (they burn eFuses): whoever can flash the station over USB can still run any firmware on it. The signature protects the way over the network, not the device in someone's hands.
- The private key never goes into the repository or the extension. The maintainer's key is a secret of the GitHub environment `release`: only the signing job of `firmware-release.yml` gets it, for a `v*` tag and after the maintainer's approval, and that job does not build anything. Whoever controls the maintainer's GitHub account could still sign an update; a station installs one only after the person who paired it uploads the file and someone taps on the station.

## Station (firmware)

### Network

- Talks only to the Prusa Connect Local address entered in the setup portal: `http://` or `https://`, the token as `Authorization: Bearer`.
- `https://` is trusted in one of three ways, chosen in the setup portal (stored in NVS: `tls_fp`, `tls_ca`, `tls_ins`):
  - **Pinned fingerprint** (default): the handshake accepts any certificate, then the SHA-256 of the server certificate must equal the stored fingerprint before the request (and the token) is written. Without a stored fingerprint nothing is sent; the fingerprint seen is only shown, under Settings and in the portal, for the person to compare and enter.
  - **CA certificate** (PEM, at most 3000 bytes): mbedTLS checks the chain and the host name; a failed check is reported as "certificate not trusted".
  - **No check**, only when the checkbox is ticked: encrypted, any certificate accepted (`setInsecure()`).
- The setup portal (`192.168.4.1`) runs only while the setup is incomplete or after "Setup" is chosen on the station. Its network is WPA2 with a 10-character password from the ESP32's hardware random number generator, new at every start and shown only on the station's screen. The form never shows the stored Wi-Fi password or token; empty fields keep them. Values are HTML-escaped.
  - While it is open the station is in no other network (`WIFI_AP`), as the web server listens on every interface. Each request is also refused unless the station runs its access point only, the connection came in on the setup address and the `Host` header names it. The form carries a random key made at every opening; a save without it is refused.
  - The stored token goes only to the server it was entered for: with another scheme, host or port, or a weaker check of the certificate ("do not check" newly chosen, fingerprint or CA removed), the token must be entered again (`needsNewToken` in `firmware/src/core/tls.cpp`). Another fingerprint or CA in place of the old one keeps it.
  - The setup of a station already set up closes when the settings are left and after ten minutes. The first setup stays open until it is saved; there is no token yet.
- No other services: no web server outside the portal, no mDNS. Updates are fetched by the station from the module (see "Firmware updates"); nothing listens for them.

### Stored data

- NVS namespace `pss`: Wi-Fi name and password, server address, token, pairing key, how the server is trusted (fingerprint, CA certificate, no-check flag), module namespace, language, skin, scale calibration. **Not encrypted** (no flash encryption): whoever has the station can read the token.
- LittleFS on the `spiffs` partition: language and skin files from the extension, with their revision. Names are checked against the same patterns as above before a path is built; files over 64 KiB are not read.

### Parsing on the station

- JSON with ArduinoJson; tag memory and texts with length checks. A language text with other placeholders than the English one is dropped and the English text is used.

## Build and supply chain

- Prusa Connect Local is cloned at `CORE_COMMIT` (`v0.1.0-beta.3`) and refused unless it is `CORE_SHA` (`extension/Makefile`).
- The page's dependencies are pinned in `extension/ui/pnpm-lock.yaml` (frozen installs, transitive dependencies only from the registry, new versions only after seven days).
- The NFC library (STMicroelectronics/ELECHOUSE, licence SLA0052) is cloned at a fixed commit by `firmware/tools/fetch_nfc.py` and is not in the repository; the script applies `firmware/tools/st25r3916-i2c-no-irq.patch` (interrupt registers polled on I2C, the M5Stack Unit NFC has no interrupt line). PlatformIO itself is installed with hashes (`firmware/tools/pio-requirements.txt`). Its platform, toolchain and most libraries are pinned to versions in `firmware/platformio.ini`, not to hashes; LovyanGFX is pinned to a commit. The fonts are converted with `lv_font_conv` 1.5.2 (one npm package with its dependencies inside, checked against its SHA-256) from LVGL v8.3.11's font files, fetched at build time and checked as well.
- GitHub Actions are pinned to commit SHAs. CI: tests and builds, Gitleaks, Trivy, Semgrep, CodeQL (Go, Actions), and a check that commit messages carry no session links.

## Open points

| Point | Risk | Plan |
|---|---|---|
| "Do not check the certificate" can still be chosen | With it, a machine in the network that can redirect the station's traffic gets the token | Off by default; the portal and the README call it unsafe |
| Token in NVS without flash encryption | Someone with the station in hand reads the token | Use a token for the station only, revoke it when lost. Flash and NVS encryption are deliberately not used: they burn eFuses, which cannot be undone, a mistake can make the board unusable, and afterwards the station can no longer be flashed over USB. The project does not do anything that can damage the hardware. |
| Only the person who paired a station can change, unpair or update it | If that person's account is gone, the station cannot be changed or unpaired from the page | Remove the module's `pair/<id>` record on the host (or the module's data) |
| The pairing key is kept in NVS without flash encryption, like the token | Someone with the station in hand can read it and act as the station | Unpair the station on the page; it pairs again with a new key |
| Paired stations are not limited | A person who may operate the module can pair many stations, one code from a screen at a time | Waiting stations are limited to 16; pairing needs the code shown on a station |
