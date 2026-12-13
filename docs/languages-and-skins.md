# Languages and skins

The station shows its texts in a language and its screens in a skin (a set of
colours). English, German and four skins are built into the firmware. More
come as files: upload them on the **Spool station** page, choose them per
station on the page or on the station under Settings → Language and look. A
station loads the file it needs from the extension and keeps it in its flash,
so it works offline and after a restart.

## Language files

Format `pss-lang/1`, UTF-8 JSON:

```json
{
  "format": "pss-lang/1",
  "code": "fr",
  "name": "Français",
  "texts": {
    "home_title": "Balance à bobines",
    "home_place_spool": "Posez une bobine",
    "spool_remaining": "%s g restants"
  }
}
```

- **code**: lower case, two or three letters, an optional region
  (`fr`, `pt-br`). A file for `en` or `de` replaces the built-in language.
- **name**: as the language calls itself, up to 40 characters.
- **texts**: the keys of [firmware/lang/en.json](../firmware/lang/en.json).
  Download English on the page and use it as the template. Texts left out
  stay English. Unknown keys are dropped.
- Every text keeps the `%s` of the English one, as many and no other `%`
  directive; the station fills them in (a weight, a slot). A percent sign is
  `%%`. A file with a text that breaks this rule is refused, with the keys
  named. Texts are at most 200 bytes.
- The screen font has Latin-1, Latin Extended-A (Polish, Czech, Turkish, …)
  and Cyrillic. Letters outside these show as gaps.

## Skin files

Format `pss-skin/1`:

```json
{
  "format": "pss-skin/1",
  "id": "ocean",
  "name": "Ocean",
  "colors": {
    "accent": "#1E88E5",
    "background": "#0B1520"
  }
}
```

- **id**: `a-z`, `0-9`, `_`, `-`, up to 32 characters. A file for a built-in id
  replaces the built-in skin.
- **colors**, each `#RRGGBB`, any left out come from Prusa Pro:

| colour | used for |
| --- | --- |
| `accent` | buttons, highlights |
| `accent_text` | the accent as text on the background (defaults to `accent`) |
| `on_accent` | text on buttons |
| `secondary` | second-level surfaces |
| `on_secondary` | text on them |
| `background` | the screen |
| `bar` | the title bar |
| `text` | normal text |
| `muted` | hints and second lines |
| `error` | error messages, offline sign |
| `success` | online sign, steady weight |

Built in: **Prusa Pro** (default, `prusa_pro`), **Mint** (`mint`), **Prusa
Orange** (`prusa_orange`), **Voron Red** (`voron_red`); the files are in
[firmware/skins](../firmware/skins).

## Who decides

The extension keeps one language and one skin per station. A choice on the
page or on the station (while online) changes it; the station follows within
seconds. A choice made on the station while it is offline (only built-in
languages and skins then) wins at its next connect. If an uploaded file is
deleted, stations that used it fall back to English or Prusa Pro.

## Changing the built-in ones

Edit `firmware/lang/*.json` or `firmware/skins/*.json`, then `make assets`: it
regenerates `firmware/src/core/assets_gen.inc` and copies the files to the
extension. CI fails when either is out of date.

## Page routes

`GET /assets`, `GET|PUT|DELETE /languages/{code}`, `GET|PUT|DELETE /skins/{id}`,
and `PATCH /stations/{id}` with `lang` or `skin`; see `extension/openapi.json`.
