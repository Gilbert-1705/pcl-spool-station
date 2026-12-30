# PCL Spool Station

*Deutsche Fassung: [README.de.md](README.de.md)*

A filament scale with an NFC reader and a touch screen for [Prusa Connect Local](https://github.com/prusa3d/prusa-connect), the self-hosted Prusa Connect server. Put a spool on it and the station reads its [OpenPrintTag](https://github.com/OpenPrintTag/openprinttag-specification), shows the spool from the **Materials** extension, saves the weight that is left, writes tags for spools that have none and puts a spool into a printer's slot or head, MMU included. The repository is `pcl-spool-station`.

It has two parts, both in this repository:

- **the firmware** for the station (`firmware/`): ESP32-S3 with a 3.5" touch screen (WT32-SC01 Plus), a NAU7802 load cell amplifier and an ST25R3916 NFC reader (M5Stack Unit NFC). English and German on the screen; more languages and colour skins as files you upload ([languages and skins](docs/languages-and-skins.md)).
- **the extension** for Prusa Connect Local (`extension/`): a module with a small Go process and a page, **Spool station**, that shows every station live and can send a spool to one.

The station knows nothing about materials or databases. The extension does the thinking, next to Materials. See [docs/architecture.md](docs/architecture.md) and the [device API](docs/device-api.md).

Status: **beta (0.2.6)**. Built against Prusa Connect Local **v0.1.0-beta.3** and checked against the Materials API 0.3.1. The extension is tested against a simulated Materials extension and the OpenPrintTag sample tags; the firmware's logic is tested natively and the firmware builds for the ESP32-S3. The extension has run on Prusa Connect Local 0.1.0-beta.3 against a simulated station. The firmware runs on the station (WT32-SC01 Plus, NAU7802, M5Stack Unit NFC) against Prusa Connect Local 0.1.0-beta.3: pairing, weighing, calibration, saving weights, reading and writing ICODE SLIX2 tags and assigning slots work.

## Screens

<p align="center"><img src="docs/screens/boot.png" width="480" alt="Boot screen: a spool on a scale, the scale's display counts to 100 g while the station starts"></p>

| | |
|---|---|
| ![Home](docs/screens/en/home.png) | ![A spool](docs/screens/en/spool.png) |
| ![Spools of a material](docs/screens/en/spools.png) | ![Settings](docs/screens/en/settings.png) |
| ![Setup](docs/screens/en/setup.png) | ![Pairing](docs/screens/en/pairing.png) |

Drawn by the screen simulator from the firmware's own code (`cd firmware/sim && make docs`), with made-up data. The boot screen counts to 100 g as the start goes on; after five minutes without use the station shows the same picture as a screen saver.

## How it works

1. The station sends its weight and the tag it sees to the extension, about once a second while something changes.
2. The extension reads the tag. An OpenPrintTag's instance UUID is the spool's UUID in Materials; the extension also remembers which tag UID belongs to which spool.
3. On the station you choose or create the material and the spool, then **save the weight**: the extension stores the gross weight minus the empty spool as the weight left in Materials. An unknown empty weight is asked for once and remembered.
4. A spool without a tag gets one: the extension builds the OpenPrintTag image, the station writes it block by block, reads every block back, and the extension checks it before it links the tag.
5. A spool can go into a printer's tool or MMU slot, or come out again, through Materials.
6. On the page **Spool station** you see every station live and can send a spool to one, for example to weigh it.

## Requirements

| Part | Example |
|---|---|
| Board | WT32-SC01 Plus (ESP32-S3, 16 MB flash, 2 MB PSRAM, 3.5" 480×320 touch screen) |
| Scale | Load cell (1–5 kg) and a NAU7802 board on the external I2C connector (SDA 10, SCL 11) |
| NFC | M5Stack Unit NFC (ST25R3916) on SDA 13, SCL 14, I2C address 0x50 |
| Tags | NXP ICODE SLIX2 (ISO 15693), as OpenPrintTag uses |
| Enclosure | The printed parts of [OpenTag Station](https://www.printables.com/model/1885872-opentag-station) by 76cb on Printables (not part of this repository) |
| Server | Prusa Connect Local v0.1.0-beta.3 or newer with the Materials extension and a record store (see below) |

## Install the extension

Once the extension is published on the Prusa Plugin Marketplace, install it in Prusa Connect Local under **Settings → Extensions**. Until then, build a release folder and install it on the server (needs Go 1.26, Node 22 and pnpm):

```bash
make core       # fetches the Prusa Connect Local source tree into extension/.core and builds its UI libraries
make test-extension
make release    # builds extension/release/spool-station/ and extension/release/spool-station-<version>.tar.gz
prusa-connect module add github.com/gilbert-1705/pcl-spool-station@0.2.6 -from extension/release/spool-station -approve
```

Approve its call to `com.github.aux.prusa3d.materials`. The page appears under Extensions as **Spool station**.

The extension keeps its stations, pairings, languages and skins in the server's record store. Prusa Connect Local serves it only where a record backend is declared, and the first-run wizard declares none. Without one the server does not start the extension and names the reason (`RESOURCE_RECORDS_UNSERVED`). Declare one in the server's `config.yaml` and restart the server:

```yaml
resources:
  db:
    records:
      type: core/sqlite
      config:
        path: config/config.d/records.db
``` Changes are listed in [CHANGELOG.md](CHANGELOG.md).

### Options

| Option | Default | Meaning |
|---|---|---|
| `firmware_public_key` | empty | ECDSA P-384 public key (PEM or base64 DER) station firmware is signed with. Empty turns firmware uploads off. |
| `empty_weights` | Prusament (cardboard) 193 g, Plastic 1 kg 250 g, Cardboard 1 kg 140 g | Empty spool weights the station offers when a spool has none, as a list of `{label, grams}`. |

More can be added on a station without editing the options: put an empty spool on the scale, then *Settings → Scale → Weigh an empty spool*, give it a name and save. The extension keeps it (Materials takes an empty weight only when a spool is made) and every station offers it from then on; the page lists them under *Empty spool weights*, where they can be deleted. At most 30.

Firmware updates through the page need two approvals at install: the data directory and the upload route `PUT /stations/{id}/firmware` (up to 8 MiB). Make a key pair once with `python3 firmware/tools/sign_firmware.py keygen …`, keep the private key out of the repository, and put the printed public key into `firmware_public_key`. Sign each build with `… sign --key … --version x.y.z firmware.bin out.pssfw` and upload the `.pssfw` on the station's card; only the person who paired the station can. The firmware takes updates only if it was built with the public key: the build reads it from `PSS_FIRMWARE_KEY_FILE` or `~/firmware-signing.pub` (a build without it runs normally and refuses every update). The station shows *Update x.y.z* on its start screen and installs only after a tap; it checks SHA-256 and signature before it boots the new image, and goes back to the previous firmware if the new one gets no answer from the server within three minutes.

## Set up the station

1. Flash the firmware, either a release image or your own build (see "Firmware: release images or your own build" below).
2. On first start the station opens a Wi-Fi network `PCL-Spool-xxxx`. Its password is shown on the station's screen. Join it and open `http://192.168.4.1`.
3. Enter your Wi-Fi, the address of Prusa Connect Local (for example `https://connect.example` or `http://192.0.2.10:8080`), an API token and the language. Create the token in Prusa Connect under Settings → API credentials, with scope **operate**. Use a token for this station only.
4. For an `https://` address, choose how the station trusts the server (section "Only for https://" in the form):
   - **Fingerprint** (default way): leave the field empty and save. The station connects, sends nothing and shows the SHA-256 fingerprint of the server's certificate under Settings and in the form ("Last shown by the server"). Compare it with the certificate in your browser, enter it and save again. From then on the station sends the token only to a server with exactly this certificate. After a certificate change, enter the new fingerprint; the token is kept.
   - **CA certificate**: paste the PEM of the CA that issued the server certificate (for example your own home CA). The chain and the host name are checked; use a host name in the address, not an IP address.
   - **Do not check the certificate**: encrypted, but any certificate is accepted. Only for a network you trust.

   Without one of these the station refuses `https://` servers.
5. Pair the station: it shows a 6-digit code. Open the page "Spool station" in Prusa Connect and enter the code at the station marked "not paired". From then on only this station, with the key it made, can speak as itself; after "Unpair" on the page it makes a new key and shows a new code.
6. Tare the empty scale and calibrate it with a known weight under Settings.

Language and look can be changed on the station (Settings → Language and look) or for each station on the page.

To change the Wi-Fi or the server later, open *Settings → Connection → Network and server* and join the setup network again. The station is offline meanwhile; the setup closes when you leave the settings, or after ten minutes. For another server, or a weaker certificate check, enter the API token again.

### Firmware: release images or your own build

**Release image.** Each [release](../../releases) carries the firmware built by GitHub Actions from the tagged commit:

- `pcl-spool-station-<version>-full.bin`: bootloader, partition table and firmware in one file, for the first flash over USB:
  `esptool.py --chip esp32s3 write_flash 0x0 pcl-spool-station-<version>-full.bin`
- `pcl-spool-station-<version>-app.bin`: the firmware alone, without a signature.
- `pcl-spool-station-<version>.pssfw`: the same firmware, signed with the maintainer's key, for updates through the page.
- `SHA256SUMS` for all of them.

A release image has the maintainer's public firmware key built in. It takes updates only if they are signed with the maintainer's key: put the public key from the release notes into the option `firmware_public_key` and upload the signed `.pssfw` files from later releases. You cannot sign updates for it yourself.

**Your own build.** To sign your own updates, build the firmware with your own key (needs Python 3, Node 22 and PlatformIO 6.1). Make a key pair once (`python3 firmware/tools/sign_firmware.py keygen --private ~/firmware-signing.pem --public ~/firmware-signing.pub`), then `cd firmware && pio run -e station -t upload`. The build fetches the NFC library, converts the fonts and builds in the public key from `~/firmware-signing.pub` (or `PSS_FIRMWARE_KEY_FILE`). Without a key file the firmware runs normally and refuses every update.

The NFC driver in every firmware image is STMicroelectronics code under SLA0052: use the firmware only with the ST25R3916 reader it is built for (see [NOTICE](NOTICE)).

## Network and security

- The station talks only to the Prusa Connect Local address you enter, with the API token as a bearer token. The extension makes no connections outside Prusa Connect; it calls Materials through the host, as the person the token belongs to.
- Use `https://` for the server address where you can. By default the station checks the server's certificate against a pinned fingerprint or a CA (see the setup); not checking it is an option you have to choose. On `http://` the token travels in the clear on your network.
- Each station is paired once with a code from its screen. It proves itself with a random key it made; the extension keeps only the key's SHA-256. Requests that speak for a station without its key are refused. Only the person who paired a station can rename it, change its look or selection, unpair it or update its firmware; languages, skins and saved empty weights are shared by everyone who operates the module.
- The setup network is WPA2-protected with a password that is new at every start and shown only on the station's screen. The setup page is reachable in that network only.
- Details for reviewers: [docs/security-notes.md](docs/security-notes.md). Reporting vulnerabilities: [SECURITY.md](SECURITY.md).

## Develop

```bash
make test       # Go tests of the extension, native tests of the firmware
make check      # type check of the page
make assets     # after editing firmware/lang/*.json or firmware/skins/*.json
cd firmware/sim && make        # draw the station's screens on a PC (out/*.png)
cd firmware/sim && make docs   # and refresh the pictures in docs/screens
```

Go 1.26, Node 22, pnpm 11, Python 3 and PlatformIO 6.1 are needed.

## Limitations and plans

- A pinned fingerprint has to be entered again when the server's certificate changes (for example a renewed Let's Encrypt certificate); a CA certificate avoids that.
- The API token is kept in the ESP32's NVS without flash encryption. Someone with the station in hand can read it; use a token for this station only and revoke it when the station is lost. Flash encryption is left out on purpose: it burns eFuses for good, a mistake can make the board unusable, and the station could no longer be flashed over USB.
- Planned: hardware status on the page, setting a location while weighing.

## Credits

- The idea and the hardware design come from OpenTag Station by 76cb: the [firmware](https://github.com/76cb/OpenTag-Station) and the [print files](https://www.printables.com/model/1885872-opentag-station) the scale is built from. This project is separate software for Prusa Connect Local and its Materials extension, written for this hardware; it contains none of OpenTag Station's code, texts or files. The print files are on Printables under their author's terms.
- [OpenPrintTag](https://github.com/OpenPrintTag/openprinttag-specification) by Prusa Research.
- Built on [Prusa Connect Local](https://github.com/prusa3d/prusa-connect) by Prusa Research a.s.

Other works this project uses, and their licences, are listed in [NOTICE](NOTICE).

## Licence

MIT, see [LICENSE](LICENSE).
