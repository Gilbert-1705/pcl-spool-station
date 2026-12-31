# Changelog

All notable changes to this project are documented here. The format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and the project uses [Semantic Versioning](https://semver.org/).

## [Unreleased]

## [0.2.6] - 2026-12-30

The setup and the pairing are stricter. Update the stations too: the changes to the setup are in the firmware.

### Added
- Page: a station that waits to be paired can be removed from the list ("Remove from the list", `DELETE /stations/{id}`), which frees its place among the 16 that may wait. A paired station is unpaired first; one that is still on asks again and comes back.

### Security
- Station: the setup page is served in the station's own setup network only. The station leaves the home Wi-Fi while the setup is open and joins it again afterwards.
- Station: the setup of a station already set up closes when its settings are left, and after ten minutes. The first setup stays open until it is saved.
- Station: the setup asks for the API token again when the server's scheme, host or port changes, or when its certificate is to be checked less strictly. Another fingerprint or CA in place of the old one keeps the token.
- Station: the setup form is accepted only from the page the station served, and only under its own address.
- Extension: when a stored pairing cannot be read, the request is refused with 503 `station/STORE_UNAVAILABLE` and nothing is changed or removed; the page shows "pairing unknown". Only a missing record counts as "not paired". Likewise, a station's name and look are kept when its record cannot be read.
- Firmware build: PlatformIO and everything it needs from PyPI is installed with hashes, and `lv_font_conv` is downloaded as one package and checked against its SHA-256. The packages from the PlatformIO registry are still pinned by version only.

### Changed
- Release: `firmware-release.yml` signs the station firmware and attaches the `.pssfw`, in a job of its own that waits for the maintainer's approval in the environment `release`. The maintainer's private firmware key is now a secret of that environment; before, updates were signed by hand. Stations and their built-in key do not change. See `docs/releasing.md`.
- Firmware build: LovyanGFX 1.2.27 comes from its commit on GitHub. The PlatformIO registry no longer offers this version, so no firmware could be built.

## [0.2.5] - 2026-12-28

Answers the marketplace review of 0.2.3, which was not published. 0.2.4 was only a test build of the firmware update and was never released; a station that ran it takes 0.2.5 through the page.

### Fixed
- Extension: clearing the selection of a station that does not exist answers 404 `station/UNKNOWN_STATION` instead of 204.
- Page: a station paired by someone else says so and hides the controls that person alone may use.
- Station: a server that cannot be reached reads "no connection to <address>:<port>" instead of "connection refused, TLS ERROR - Generic error". arduino-esp32 reports a TCP connection that does not come about, or a handshake that times out, as mbedTLS' generic error, which pointed to a certificate problem that was not there. Real TLS errors are still named, with mbedTLS' text.

### Security
- Extension: the spool or material chosen for a station on the page is looked up in Materials as the person choosing before it is stored. Before, any spool id was stored, and with "Save weight by itself" on the station weighed to it. A spool or material the person cannot see is refused as Materials refuses it (404 `station/UNKNOWN_SPOOL`).
- Extension: at most 16 stations wait to be paired. `hello` from a new station answers 429 `station/TOO_MANY_STATIONS` while 16 wait; a waiting station not heard from for a day is forgotten when room is needed. Before, every unpaired id sent left a record.
- Extension: a crafted tag can no longer make the tag parser panic: an NDEF record whose id length lies past the memory, and a negative auxiliary region size, are refused. Fuzz tests for the tag parser and the CBOR decoder.
- Extension: every request without a person is refused with 403 `station/NO_PERSON`, on every route, and the eight page routes that change data check it themselves as well. The host passes a person for every signed-in person and token.
- Extension: only the person who paired a station may rename it, change its language or skin, or set and clear the spool chosen for it on the page, as only that person could already unpair it or update its firmware (403 `station/NOT_YOUR_PAIRING`). A station not paired may still be changed by anyone who operates the module. Languages, skins and saved empty weights stay shared by everyone who operates the module; `docs/security-notes.md` now lists who may do what on every route.
- Extension: limits on the numbers a station sends: the live gross weight is held to −2000 … 20000 g (an overloaded load cell keeps the station online) and refused beyond ±1000000 g, `spool_id` must not be negative; for a new spool `empty_g` at most 2000, `full_g` 0 to 20000 and `location` 0 to 2147483647.
- Extension: Go 1.26.12. With 1.26.11, govulncheck reported GO-2026-7052 (`net/http`) as reachable; 1.26.12 also fixes `mime` and `mime/multipart`.
- Page build: `minimatch` 11 through a pnpm override (GHSA-g3hv-75wg-m249, GHSA-c859-jr93-m5j4). It is only used when linting and never shipped.

### Changed
- CodeQL action 4.39.6.

## [0.2.3] - 2026-12-19

First public release.

### Added
- Release: `firmware-release.yml` builds the station firmware for each published release with the maintainer's public firmware key (repository variable `PSS_FIRMWARE_PUBLIC_KEY`) and attaches an app image, a full image for the first flash over USB and `SHA256SUMS`. `release.yml` hands the extension to the Prusa Plugin Marketplace. The private key stays off GitHub; see `docs/releasing.md`.
- Extension: firmware updates for the stations, extension side. The person who paired a station uploads a signed image on the page (`.pssfw`, made by `firmware/tools/sign_firmware.py`, ECDSA P-384 over version, size and SHA-256); the extension checks it against the new option `firmware_public_key`, keeps it in its data directory and offers it in the answer to `state`. The station fetches it in chunks of 256 KiB (`POST /device/v1/firmware/chunk`) and reports the result (`POST /device/v1/firmware/result`). Needs the data directory and the staged upload route, which the operator approves.
- Firmware: updates from the extension. The start screen shows *Update x.y.z* for an offered version newer than the running one; after a tap the station fetches it in chunks, writes it to the free app slot, checks SHA-256 and the ECDSA P-384 signature with the public key built in (`tools/firmware_key.py`, from `PSS_FIRMWARE_KEY_FILE` or `~/firmware-signing.pub`; no key, no updates) and only then restarts into it. The new firmware is kept after its first answer from the server; otherwise the bootloader goes back to the previous one after 180 s or a crash. The outcome is reported to the extension. "Later" hides the offer until another version is offered.
- Station: "Weigh an empty spool" under Settings, Scale. An empty spool on the scale is saved under a name; the extension keeps it and every station offers it with the presets of the option `empty_weights` (the same name replaces a preset). The page lists the saved weights under "Empty spool weights" and deletes them. At most 30. Routes `POST /device/v1/empty-weights`, `GET /empty-weights`, `DELETE /empty-weights/{id}`.
- Station: a boot screen with the project's picture, a spool on a scale and the name. The scale's display counts from 0 to 100 g as the start goes on (display, scale, NFC, files, Wi-Fi, server) and the spool fills with it, so a start that hangs shows where.
- Station: a screen saver. After five minutes without a touch, a weight change or a tag, the boot picture with the time on the scale's display, dimmed and moved by a pixel or two every few seconds; 15 seconds later the backlight goes off. A touch, a weight or a tag wakes the screen; the waking touch presses nothing.
- Station: an option under Settings, "Save weight by itself" (off by default): once a spool lies still on the scale its weight is saved without a tap, and again only when it moved by 2 g or more.
- Station: taking a spool off the scale (under 20 g after at least 50 g) goes back to the start screen.
- Station: a tag symbol next to the Wi-Fi symbol while a tag lies on the reader (dim while it is read). When the tag of the spool on the screen is taken away and nothing lies on the scale, the spool closes after 30 seconds and the station goes back to the start screen; a tag back in time keeps it open.
- Station: the start screen is laid out in the middle: the weight, a line on what to do, and two buttons, "Choose spool" and "New spool". "New spool" asks for the material and goes straight on to the new spool from the scale.
- Station: a new look for every screen. A spool shows its name and what is left in a header that shrinks to one line as its details scroll under it, with the weight on the scale and how full the spool is while the header is full. Saving a weight shows what was saved before, the new value and the difference first. The settings are a list of five groups (scale, saving, screen, connection, system), each a page of its own, with brightness under Screen. Calibration is a two-step assistant. Messages are toasts at the bottom that go by themselves unless they report an error. Lists show a spool's or material's colour, what is left and where it is.
- Station: the clock on the screen saver is set from the Date header of the server's answers: no time server, nothing beyond the one connection. Shown in Central European time with summer time; "--:--" until the first answer.
- Station: a small thank-you, hidden in the settings.
- Station: "Details" on a spool shows manufacturer, material, colour, full and empty spool weight.
- Station: tare and calibration say whether they worked ("Calibrated: the scale now reads 500 g", or why not).
- Screens in the README (English and German) and an animated boot screen (APNG), drawn by the simulator (`make docs`).
- Screen simulator (`firmware/sim`, `make`): draws the station's screens on a PC with the firmware's UI code, LVGL settings and fonts and writes them as PNG files, in English and German. `tools/gen_fonts.py` also runs on its own for it.

### Security
- Page build: Vite 8.3.4 → 8.3.8 (GHSA-p4f5-76q4-ffq7, remote code execution through a network-exposed Vite dev server; this project only runs `vite build`).
- Stations are paired with the module: a station makes a random key and shows a 6-digit code; a person enters the code on the page ("Pair"). The module keeps only the key's SHA-256 and refuses requests that speak for a station without its key. Five wrong codes block pairing for ten minutes; only the person who paired a station can unpair it; an unpaired station makes a new key. Before, anyone who could operate the module could act as any station.
- The station checks the certificate of an `https://` server: against a pinned SHA-256 fingerprint or a CA certificate entered in the setup. Without either it sends nothing and shows the fingerprint it saw, under Settings and in the setup form. Not checking is an option that has to be ticked ("Do not check the certificate"). Until 0.2.0 any certificate was accepted.

### Fixed
- Licensing: the NFC driver patch (`firmware/tools/st25r3916-i2c-no-irq.patch`, STMicroelectronics SLA0052) now comes with the licence text, its conditions and disclaimer (`st25r3916-i2c-no-irq.LICENSE`), as SLA0052 asks for source passed on. `NOTICE` sums up what applies to source and to firmware images.
- Firmware: a firmware update stopped with "flash write failed" (Wrong Magic Byte). Prusa Connect Local sends the chunks with `Transfer-Encoding: chunked`, and the station wrote the chunk sizes of the HTTP body into the app slot along with the image. It now reads the body with `HTTPClient::writeToStream`, which takes off the chunk framing. The slot was aborted every time; the running firmware stayed.
- Station: a slot Prusa Connect refuses says why and what to do, instead of "the material on this tool cannot be changed now": another material loaded (and which, e.g. "The printer has PLA loaded. Change the filament on the printer first."), no filament, printing, busy, or a spool the printer read off its NFC tag. The module passes the reason of Materials' tool rules on as its own codes (`station/TOOL_*`).
- Station setup: the server address is taken as typed by a phone keyboard. Scheme and host are lowercased, spaces and trailing slashes removed; the form field no longer capitalizes or autocorrects (also the Wi-Fi name). Before, `Https://…` was refused.
- Station screen: "back" from Language and look returns to where it was opened. From the setup screen it went to the settings and then to the pairing screen, so the setup screen with the Wi-Fi password could not be reached again.
- Station screen: long texts wrap at the screen width instead of being cut off (setup, pairing and settings hints).
- Station screen: the pairing screen offers the settings instead of a "back" that led to itself, and the setup screen stands in for it while no server is set.
- Station screen: the busy spinner sits in the top bar instead of over the buttons.
- Station screen: the top bar with the settings is shown again. Setting the theme removed the screen's column layout, so the content was drawn over the bar and an empty strip was left at the bottom. The layout is set again after every theme, the screen no longer scrolls, and the keyboard lies over the content instead of joining the column.
- Station screen: switches the screen handles itself (details) show at once instead of with the next change from the worker.
- Station screen: long texts really wrap now (setup, pairing, hints); in a column a label takes the full width, which LVGL needs to wrap it.
- Station screen: the colour of a spool stays in front of its name; a long name wraps beside it.
- Station screen: the keyboard no longer covers the field it types into; the content ends above it and the field scrolls into view (calibration).
- Station: without a scale the home screen says "Scale not found – check its cable" instead of showing 0 g. At start the serial console names whether the NAU7802 and the NFC reader answered and which I2C addresses answer on both buses.
- Station: a tag write that fails names the block and the reason on the serial console (no answer, refused by the tag, e.g. a locked block, write error), and so does a failed read-back.
- Station: the NFC reader starts. The ST25R3916 driver needed an interrupt line even on I2C and refused to start without one; the M5Stack Unit NFC has none. `tools/fetch_nfc.py` now applies a small patch to the pinned driver that polls the interrupt registers instead.
- Station: a NAU7802 that the Adafruit library refuses at start (it insists on 0xF in the low nibble of the revision register) is started step by step instead; the log names the register values and the step that fails.
- Station: the weight is shown and booked in whole grams and only moves when the filtered weight leaves the shown gram by more than 0.7 g; under 1 g it reads 0. Noise of a few tenths no longer makes the display flicker.
- Station: no error lines on the serial console for language and skin files that are not cached yet.
- Station: the scale is no longer taken for missing when its internal or offset calibration fails on a first try; both are tried three times and a failure is logged. The settling wait has a time limit.
- Station: "Prusa Connect not reachable" says where it failed (DNS and host name, address and port, TLS error) and logs it with the free memory on the serial console.
- The extension needs the server's record store and now says so: the manifest requires `core-state.get`, `put`, `list` and `delete`, so Prusa Connect Local does not start it without a record backend (`RESOURCE_RECORDS_UNSERVED`) instead of starting it and failing every request. The README shows how to declare one. A record store that fails answers the new code `station/STORE_UNAVAILABLE` (503) instead of `station/BAD_REQUEST`, without the host's error text.

### Changed
- Credits and requirements name the hardware design of OpenTag Station by 76cb and link its print files on Printables.

## [0.2.0] - 2026-12-13

First version on GitHub. Not released.

### Added
- Languages and colour skins as files. English and German and the skins Prusa Pro (default), Mint, Prusa Orange and Voron Red are built in (`firmware/lang/`, `firmware/skins/`). Further files are uploaded, checked, downloaded and deleted on the page; each station's language and skin is chosen on the page or on the station ("Language and look"). The station loads the file it needs, keeps it in flash and uses it offline. Texts whose placeholders differ from the English ones are refused. Format: [docs/languages-and-skins.md](docs/languages-and-skins.md).
- Fonts with Latin Extended-A and Cyrillic.
- The setup network is protected with WPA2; its password is new at every start and shown on the station's screen.

### Changed
- Module path `github.com/gilbert-1705/pcl-spool-station`, namespace `com.github.aux.gilbert-1705.pcl-spool-station`.
- Built and tested against Prusa Connect Local v0.1.0-beta.3 (`CORE_COMMIT`, checked against `CORE_SHA`); the Materials API is checked against 0.3.1.
- The extension's build files live in `extension/` (`Makefile`, `scripts/pack.sh`, `.core`), so the Prusa Plugin Marketplace builder can build it with `path: extension`.

### Security
- Request bodies must be `application/json` (415 otherwise); answers carry `X-Content-Type-Options: nosniff` and `Cache-Control: no-store`.
- Calls to Materials are refused (403) when a request names no person, so none runs with the module's own grants.
- Station ids are checked before any record is read; firmware strings are limited to 40 bytes.
- The setup portal's example address is a documentation address (`192.0.2.10`). See [docs/security-notes.md](docs/security-notes.md) for the open points.

## [0.1.0] - 2026-12-13

First build, not published.

### Added
- Extension: device API for the station, page "Spool station", OpenPrintTag encoder and parser, calls to Materials as the person the station's token belongs to.
- Firmware for the ESP32-S3 (WT32-SC01 Plus) with NAU7802 scale and ST25R3916 NFC reader: weighing, reading and writing tags, choosing material and spool, saving the weight, slots; setup portal.
