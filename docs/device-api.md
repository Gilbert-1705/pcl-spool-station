# Device API

The station talks to the extension over PCL's HTTP API. Every path below is
relative to the module's mount:

```
https://<pcl>/api/v1/modules/<namespace>/
```

For a module installed from `github.com/gilbert-1705/pcl-spool-station` the
namespace is `com.github.aux.gilbert-1705.pcl-spool-station`.

Every request carries `Authorization: Bearer <token>`, a PCL API token of
scope `operate`. Bodies are JSON, at most 1 MiB. Binary tag memory travels as
base64 (standard alphabet, padded). Errors are RFC 9457 problem+json with a
stable `code` the station maps to a translated text.

## Station

### `POST /device/v1/hello`

Sent after boot and after every reconnect.

```json
{ "station": "st_3f9a0c11d2e4", "firmware": "0.2.0", "lang": "de", "skin": "prusa_pro",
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

`tag` is `null` when no tag is in the field. The answer may carry a choice
made on the PCL page, which the station opens:

```json
{ "selection": { "kind": "spool", "spool_id": 42 },
  "prefs": { "lang": "fr", "lang_rev": "9c1f0a7d22e4b513", "skin": "voron_red", "skin_rev": "" } }
```

`prefs` is as in the hello answer, so a change on the page reaches the
station within seconds.

## Reading

### `POST /device/v1/tags/read`

```json
{ "station": "st_…", "uid": "E004010812345678", "memory": "<base64 of the user memory>" }
```

```json
{ "format": "openprinttag",
  "spool": { "id": 42, "uuid": "…", "material": "PLA Galaxy Black", "brand": "Prusament",
             "type": "PLA", "color": "#3D3E3DFF", "remaining_g": 734, "empty_g": 193,
             "location": "Shelf", "tool": { "printer": "Mark I", "tool": "slot-2" } },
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

Books `remaining = clamp(gross − empty, 0, full − empty)` in Materials and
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
now.

### `POST /device/v1/spools/{id}/assign`

```json
{ "printer": "<device id>", "tool": "slot-2" }
```

Assigns the spool to a printer tool through Materials. `DELETE` on the same
path with the same body unassigns.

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
| `station/UNKNOWN_ASSET` | 404 | no such language or skin |
| `station/BAD_FILE` | 400 | (page only) an uploaded file cannot be used; `params.problems` lists the texts |
