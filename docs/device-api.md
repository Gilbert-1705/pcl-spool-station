# Device API

The station talks to the extension over PCL's HTTP API. Every path below is
relative to the module's mount:

```
https://<pcl>/api/v1/modules/<namespace>/
```

For a module installed from `github.com/gilbert-1705/pcl-spool-station` the
namespace is `com.github.aux.gilbert-1705.pcl-spool-station`.

Every request carries `Authorization: Bearer <token>`, a PCL API token of
scope `operate`. Every body that names a `station` also carries its `key`: 64
lower-case hex digits the station made at random and keeps, paired once on
the page (see Pairing). Bodies are JSON, at most 1 MiB. Binary tag memory travels as
base64 (standard alphabet, padded). Errors are RFC 9457 problem+json with a
stable `code` the station maps to a translated text.

## Pairing

A module gets no custom request headers from PCL, so the key travels in the
JSON body, protected by TLS like the token. The extension stores only the
key's SHA-256 (`pair/<station>`).

1. A station that is not paired sends `hello` with its `key` and a 6-digit
   `pair_code` it shows on its screen. The answer is `403
   station/PAIRING_REQUIRED`; the request is kept for ten minutes. At most
   16 stations may wait to be paired: a station the module does not list yet
   gets `429 station/TOO_MANY_STATIONS` while 16 wait. A waiting station not
   heard from for a day is forgotten when room is needed; the page can
   remove one with `DELETE /stations/{id}` (409 for a paired station).
2. A person enters the code on the page (`POST /stations/{id}/pair`
   `{"code":"482913"}`). The key's hash is stored, with the person and time.
3. From then on every request that names the station must carry that key,
   or it is answered `403 station/KEY_REFUSED`. A station not paired at all
   gets `403 station/PAIRING_REQUIRED` on every route but `hello`.

Five wrong codes block pairing that station for ten minutes
(`429 station/PAIRING_LOCKED`); a `hello` with the code that was guessed at
is answered with `params.new_code: true`, and the station shows a new code.
`DELETE /stations/{id}/pair` unpairs; only the person who paired the station
may. A station that finds itself unpaired makes a new key before it asks
again, so a copy of the old key is worth nothing.

Routes that only read or change Materials as the person (materials, spools,
printers, assign) do not speak for a station and need no key.

## Station

### `POST /device/v1/hello`

Sent after boot and after every reconnect.

```json
{ "station": "st_3f9a0c11d2e4", "key": "<64 hex digits>", "pair_code": "482913",
  "firmware": "0.2.0", "lang": "de", "skin": "prusa_pro",
  "prefs_changed": false,
  "nfc": { "chip": "ST25R3916", "tag_types": ["iso15693"] } }
```

`lang` and `skin` are what the station shows. The extension keeps its own
choice per station (set on the page or on the station) and takes the
station's only for a new station, or when `prefs_changed` is true: a person
chose them on the station while it was offline.

Answers the station's name, presets and prefs:

```json
{ "station": "st_3f9a0c11d2e4", "name": "Scale at the shelf",
  "lang": "fr", "lang_rev": "9c1f0a7d22e4b513", "skin": "voron_red", "skin_rev": "",
  "empty_weights": [ { "label": "Prusament (cardboard)", "grams": 193 } ],
  "server_time": "2026-12-13T02:10:00Z" }
```

A `*_rev` is empty for a built-in language or skin the extension has no
uploaded file for; the station uses its own. Otherwise the station loads the
file (see Language and look) once per revision and keeps it.

### `POST /device/v1/state`

Live state. About once a second while something changes, every ten seconds
otherwise.

```json
{ "station": "st_3f9a0c11d2e4", "gross_g": 1012.4, "stable": true,
  "tag": { "uid": "E004010812345678" }, "screen": "weigh" }
```

`gross_g` is held to −2000 … 20000 (an overloaded or unplugged load cell keeps
the station online); beyond ±1000000 it is refused, as no load cell reads
that. `spool_id` must be 0 or more.
`tag` is `null` when no tag is in the field. The answer may carry a choice
made on the PCL page, which the station opens:

```json
{ "selection": { "kind": "spool", "spool_id": 42 },
  "prefs": { "lang": "fr", "lang_rev": "9c1f0a7d22e4b513", "skin": "voron_red", "skin_rev": "" } }
```

`prefs` is as in the hello answer, so a change on the page reaches the
station within seconds.

When a firmware image is offered to the station and it does not run that
version, the answer carries it:

```json
{ "firmware": { "version": "0.2.2", "size": 1534976,
  "sha256": "<64 hex digits>", "signature": "<base64 DER, ECDSA P-384>" } }
```

The signature covers the text
`pcl-spool-station firmware v1\nversion=<v>\nsize=<n>\nsha256=<hex>\n`.
The station asks on its screen before it fetches the image.

## Reading

### `POST /device/v1/tags/read`

```json
{ "station": "st_…", "uid": "E004010812345678", "memory": "<base64 of the user memory>" }
```

```json
{ "format": "openprinttag",
  "spool": { "id": 42, "uuid": "…", "material": "PLA Galaxy Black", "brand": "Prusament",
             "type": "PLA", "color": "#3D3E3DFF", "remaining_g": 734, "empty_g": 193,
             "location": "Shelf", "tool": { "printer": "Printer A", "tool": "slot-2" } },
  "material": { "uuid": "…", "name": "PLA Galaxy Black", "brand": "Prusament", "type": "PLA", "color": "#3D3E3DFF" },
  "match": "link" }
```

`format` is `openprinttag`, `blank` (no NDEF or an empty one) or `foreign`
(NDEF without an OpenPrintTag record). `match` is `link`, `instance` or
`none`. `spool` is `null` when nothing matched.

## Choosing

### `GET /device/v1/materials?q=&offset=&limit=&in_stock=`

A page of materials, compact for the screen:
`{ "rows": [ { "uuid", "name", "brand", "type", "color", "spools" } ], "next": 20 }`.

### `GET /device/v1/spools?material=&offset=&limit=`

A page of spools of one material (or all):
`{ "rows": [ { "id", "uuid", "material", "brand", "color", "remaining_g", "location", "tagged" } ], "next": null }`.

### `GET /device/v1/spools/{id}`

One spool: `{ "spool": { … as in the list … } }`. Used when the page sends a
spool to the station.

### `GET /device/v1/printers`

Printers with the tools a spool can go to:
`{ "printers": [ { "id", "name", "state", "tools": [ { "id", "label", "kind", "spool_id" } ] } ] }`.

## Booking

### `POST /device/v1/spools/{id}/weigh`

```json
{ "station": "st_…", "gross_g": 1012.4 }
```

`gross_g` is 0 to 20000. Books `remaining = clamp(gross − empty, 0, full − empty)` in Materials and
answers the updated spool. Refused with `station/EMPTY_WEIGHT_UNKNOWN` when the
spool has no empty weight; the station then asks for one and sends it as
`"empty_g"` in the same request.

### `POST /device/v1/spools`

Creates one spool of a material from the scale.

```json
{ "station": "st_…", "material": "<uuid>", "gross_g": 1180, "empty_g": 193,
  "full_g": 1193, "location": 3 }
```

`full_g` is optional: without it the spool counts as full at the weight it has
now. Limits: `empty_g` above 0 and at most 2000, `gross_g` above `empty_g` and
at most 20000, `full_g` 0 to 20000, `location` 0 to 2147483647 (0: none).

### `POST /device/v1/spools/{id}/assign`

```json
{ "printer": "<device id>", "tool": "slot-2" }
```

Assigns the spool to a printer tool through Materials. `DELETE` on the same
path with the same body unassigns.

### `POST /device/v1/empty-weights`

```json
{ "station": "st_…", "label": "eSun 1 kg", "grams": 224 }
```

Keeps the weight of an empty spool the station weighed under a name
(1–32 characters, 5–2000 g). Materials takes an empty weight only when a spool
is made, so the module keeps these itself, at most 30. The same name again
(case does not count) replaces the earlier weight, also over a preset of the
module options. The answer is the list every station now offers, as in
`hello`: `{ "empty_weights": [{ "label": "…", "grams": 224 }] }`.

The page lists them with `GET /empty-weights` (`presets` from the module
options, `saved` with id, station, person and time) and deletes one with
`DELETE /empty-weights/{id}`.

## Writing

### `POST /device/v1/tags/plan`

```json
{ "station": "st_…", "uid": "E004…", "spool": 42, "memory": "<base64 of the current user memory>" }
```

```json
{ "image": "<base64 of the full user memory to write>", "first_block": 0, "block_size": 4,
  "blocks": 80, "token": "pl_9c1e…" }
```

The station writes `blocks` blocks from `first_block`. Blocks whose bytes are
already equal may be skipped.

### `POST /device/v1/tags/confirm`

```json
{ "station": "st_…", "uid": "E004…", "token": "pl_9c1e…", "memory": "<base64 read back>" }
```

The extension compares the read-back with the plan. On a match it records the
link and answers the spool as `tags/read` does. On a mismatch it answers
`station/TAG_VERIFY_FAILED` with the first differing block, and the link is
not recorded.

## Language and look

The file formats are in [languages-and-skins.md](languages-and-skins.md).

### `GET /device/v1/assets`

What the station offers on its "Language and look" screen:

```json
{ "languages": [ { "code": "en", "name": "English" }, { "code": "fr", "name": "Français" } ],
  "skins": [ { "id": "prusa_pro", "name": "Prusa Pro" }, { "id": "ocean", "name": "Ocean" } ] }
```

### `GET /device/v1/languages/{code}`, `GET /device/v1/skins/{id}`

The file: the uploaded one, else the built-in one. `ETag` is the revision.

### `PATCH /device/v1/station`

A person chose on the station. Either field may be left out.

```json
{ "station": "st_…", "lang": "fr", "skin": "ocean" }
```

Answers the prefs as above; `station/UNKNOWN_ASSET` for an unknown code or id.

## Firmware

### `POST /device/v1/firmware/chunk`

```json
{ "station": "st_…", "sha256": "<the offered image>", "offset": 262144 }
```

Answers up to 256 KiB of the image from `offset` as
`application/octet-stream`; the last chunk is shorter. Only the image
offered to this station: anything else is `station/NO_FIRMWARE_OFFER`.

### `POST /device/v1/firmware/result`

```json
{ "station": "st_…", "version": "0.2.2", "ok": false, "reason": "signature" }
```

What the station reports after an update; `reason` is cut to 120
characters. `ok` with the offered version ends the offer.

### Page: `PUT /stations/{id}/firmware`, `DELETE /stations/{id}/firmware`

`PUT` takes a `.pssfw` file from `firmware/tools/sign_firmware.py` as the
request body (a staged route: the operator approves it and the data
directory at install). Only the person who paired the station. `DELETE`
withdraws the offer. `GET /stations` shows the offer and the last result
under `update`.

## Error codes

| code | status | the station shows |
| --- | --- | --- |
| `station/BAD_REQUEST` | 400 | request rejected (firmware bug) |
| `station/UNKNOWN_SPOOL` | 404 | spool not found |
| `station/EMPTY_WEIGHT_UNKNOWN` | 409 | ask for the empty spool weight |
| `station/TAG_TOO_SMALL` | 409 | tag too small for the data |
| `station/TAG_VERIFY_FAILED` | 409 | write failed, try again |
| `station/PLAN_EXPIRED` | 409 | read the tag again |
| `station/MATERIALS_UNAVAILABLE` | 503 | Materials is not installed or not running |
| `station/MATERIALS_REFUSED` | 502 | Materials' own `title` is passed on in `detail` |
| `station/TOOL_LOADED` | 409 | assign: the printer reports another material on the tool; `detail` names it (empty when it could not be read). Change the filament on the printer first |
| `station/TOOL_EMPTY` | 409 | assign: the printer reports no filament on the tool |
| `station/TOOL_PRINTING` | 409 | assign or unassign: the printer is printing |
| `station/TOOL_BUSY` | 409 | assign or unassign: the printer is busy or in a state the rules do not trust; `detail` is the state |
| `station/TOOL_FROM_NFC` | 409 | assign: the printer read the spool in this tool off its NFC tag |
| `station/STORE_UNAVAILABLE` | 503 | the server's record store did not answer, or the station's stored pairing cannot be read (generic error on the station; it keeps its key and tries again) |
| `station/FIRMWARE_UNAVAILABLE` | 503 | (page only) no data directory or upload route granted |
| `station/FIRMWARE_KEY_MISSING` | 503 | (page only) the option `firmware_public_key` is empty |
| `station/BAD_FIRMWARE` | 400 | (page only) the image was refused; `detail` says why |
| `station/NO_FIRMWARE_OFFER` | 404 | no such image is offered to this station |
| `station/TOO_MANY_EMPTY_WEIGHTS` | 409 | 30 empty weights saved: delete one on the page |
| `station/UNKNOWN_EMPTY_WEIGHT` | 404 | (page only) no saved empty weight with this id |
| `station/UNKNOWN_ASSET` | 404 | no such language or skin |
| `station/BAD_FILE` | 400 | (page only) an uploaded file cannot be used; `params.problems` lists the texts |
| `station/PAIRING_REQUIRED` | 403 | not paired: show the code; `params.new_code` asks for a new one |
| `station/KEY_REFUSED` | 403 | paired with another key: unpair on the page, or make a new key |
| `station/WRONG_PAIRING_CODE` | 400 | (page only) the code is not the one on the station |
| `station/PAIRING_LOCKED` | 429 | (page only) five wrong codes: blocked for ten minutes |
| `station/NO_PAIRING` | 404 | (page only) the station is not asking to be paired, or not paired |
| `station/ALREADY_PAIRED` | 409 | (page only) unpair first |
| `station/NOT_YOUR_PAIRING` | 403 | (page only) only the person who paired the station may rename it, change its look or selection, unpair it or update its firmware |
| `station/TOO_MANY_STATIONS` | 429 | 16 stations wait to be paired: pair one on the page first |
| `station/NO_PERSON` | 403 | the request names no person; the host passes one for every signed-in person or token, so this is a request that did not come through it |
