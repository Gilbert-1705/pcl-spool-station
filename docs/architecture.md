# Architecture

PCL Spool Station is a filament scale with an NFC reader and a touch screen,
built for [Prusa Connect Local](https://www.prusa3d.com/p/connect-local/) (PCL).
It has two halves that ship together from this repository:

| half | where it runs | what it does |
| --- | --- | --- |
| **firmware** (`firmware/`) | the station: ESP32-S3 with a 3.5" touch screen, a load cell and an ST25R3916 NFC reader | weighs, reads and writes tags, shows the screens, talks to PCL |
| **extension** (`extension/`) | inside PCL, as a module with a Go process and a page | knows materials, spools and printers, turns tag bytes into meaning and back, books weights, assigns MMU slots |

The firmware knows nothing about materials or databases. It moves bytes and
grams, shows what the extension answers and sends what the person chose. All
decisions about the stock live in the extension, next to the Materials
extension it builds on.

```
 ┌──────────── station (ESP32-S3) ────────────┐         ┌──────────── Prusa Connect Local ────────────┐
 │ touch UI · scale · NFC (ISO 15693) · OTA   │  HTTPS  │  spool-station module (Go)  ──routes.call──▶ │
 │                                            │ ──────▶ │    device API  · page API      materials     │
 │ settings in NVS · language/skin files      │ Bearer  │    records: stations, tag links, languages,  │
 │ in LittleFS                                │         │    skins                                     │
 └────────────────────────────────────────────┘  token  │  page "Spool station" (Svelte)               │
                                                        └──────────────────────────────────────────────┘
```

## Principles

1. **One source of truth.** Spools, materials, locations and printer tools
   live in the Materials extension. The station extension stores only what
   Materials has no place for: the link between a tag UID and a spool, and
   the stations it knows.
2. **Thin device.** The firmware never parses CBOR or decides how a tag is
   laid out. It sends the raw tag memory up and writes the image the extension
   hands back, then reads it again and sends that up for verification.
3. **The person decides at the scale.** Every choice can be made on the
   touch screen: material, spool, printer slot. The PCL page is a second way
   in, not a replacement.
4. **No silent writes.** A tag is written only after the person confirms, and
   it counts as written only after the extension has compared the read-back
   with the image it planned.
5. **Languages and skins.** English and German built in, on the screen and on
   the page; further languages and colour skins as files uploaded on the page
   and loaded by the stations, which keep them in flash. The extension holds
   each station's choice; the page follows PCL's language. See
   [languages-and-skins.md](languages-and-skins.md).

## Identity

| thing | identity |
| --- | --- |
| a station | a random station id generated on first boot (`st_` + 12 hex), shown on the screen |
| a spool | the Materials spool id and its uuid |
| a tag | its 8-byte NFC-V UID (`E0…`) |
| a tagged spool | the OpenPrintTag `instance_uuid` written to the tag **is** the Materials spool uuid; the extension also records `tag/<uid> → spool` |

When a tag is read, the extension looks for the spool in this order: the
recorded link for the UID, then a spool whose uuid equals the tag's
`instance_uuid`. A tag that matches neither is shown as an unknown material
with an offer to create a spool from it.

## Weights

The station measures **gross** weight: filament plus empty spool. Materials
keeps `remaining_weight_g` as **net** filament and `full_weight_g` as gross
(filament plus spool), with `empty_weight_g` beside it.

```
remaining = clamp(gross − empty_weight_g, 0, full_weight_g − empty_weight_g)
```

When a spool has no empty weight, the station asks for it once (preset list
from the extension, or the scale with the empty spool).

## Authentication

The station calls PCL with an API token of scope `operate`, created by the
person in PCL and entered once on the station. The host authorizes the
request and tells the module who is calling; the module then calls Materials
as that person. The station never sees a password and the module never sees
the token.

## Live state

The station posts its state about once a second while something changes and
every ten seconds otherwise: weight, stability, tag present, tag UID, the
screen it shows. The extension keeps the latest state per station in memory.
The page polls it. When the person chooses a spool on the page, the extension
holds the choice and returns it in the answer to the station's next state
post, and the station opens the matching screen.

## Writing a tag

1. The station reads the whole user memory (ICODE SLIX2: 80 blocks of 4 bytes)
   and posts it with the UID.
2. The person confirms the spool. The station asks the extension for an
   image (`POST /device/v1/tags/plan`).
3. The extension builds the OpenPrintTag image: capability container, NDEF
   TLV, one `application/vnd.openprinttag` record that fills the tag, meta
   section, main section with the material and the spool uuid as
   `instance_uuid`, and a block-aligned auxiliary region. It answers the image
   and the block range to write.
4. The station writes the blocks, reads them back and posts the read-back
   (`POST /device/v1/tags/confirm`).
5. The extension compares, records the link and answers what to show.

## Repository layout

```
docs/                  architecture, device API, building
extension/             the PCL module
  main.go              wire handshake, routes, settings
  internal/opt/        OpenPrintTag: CBOR, UUIDs, tag image build and parse
  internal/materials/  typed calls to the Materials extension
  internal/station/    device API, page API, live state, tag links
  ui/                  the page (Svelte, @prusa/connect-ui)
firmware/              PlatformIO project for the station
  src/core/            hardware-free logic, tested natively
  src/hal/             display, touch, scale, NFC
  src/net/             Wi-Fi, PCL client
  src/ui/              screens and texts (en, de)
  test/                native tests
```

## Licence

MIT. The ST25R3916 driver library the firmware links is covered by its own
licence (ST SLA0052) and is fetched at build time, not kept in this
repository. The OpenPrintTag field tables are generated from the MIT-licensed
OpenPrintTag specification by Prusa Research.
