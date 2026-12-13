// Package assets holds the station's built-in languages and skins and checks
// the language and skin files people upload.
//
// lang/*.json and skins/*.json are copies of firmware/lang and firmware/skins
// ("make assets"); a test fails when they drift apart. en.json is the
// reference: its keys, their order and its placeholders.
package assets

import (
	"bytes"
	"crypto/sha256"
	"embed"
	"encoding/hex"
	"encoding/json"
	"errors"
	"fmt"
	"io/fs"
	"regexp"
	"sort"
	"strings"
	"unicode/utf8"
)

//go:embed lang/*.json skins/*.json
var files embed.FS

// The formats of the files.
const (
	LangFormat = "pss-lang/1"
	SkinFormat = "pss-skin/1"
)

// DefaultSkin is the skin a station has until someone chooses another.
const DefaultSkin = "prusa_pro"

// MaxFile is the largest language or skin file accepted.
const MaxFile = 64 << 10

// maxText is the longest text, in bytes; the station has fixed buffers.
const maxText = 200

// Colors are the colours a skin names, in the order of the firmware.
var Colors = []string{
	"accent", "accent_text", "on_accent", "secondary", "on_secondary", "background", "bar", "text", "muted",
	"error", "success",
}

var (
	langCode = regexp.MustCompile(`^[a-z]{2,3}(-[a-z0-9]{2,8})?$`)
	skinID   = regexp.MustCompile(`^[a-z0-9_-]{1,32}$`)
	hexColor = regexp.MustCompile(`^#[0-9A-Fa-f]{6}$`)
)

// ValidLangCode reports whether code is a language code a file may use.
func ValidLangCode(code string) bool { return langCode.MatchString(code) }

// ValidSkinID reports whether id is a skin id a file may use.
func ValidSkinID(id string) bool { return skinID.MatchString(id) }

// Info names a language or a skin.
type Info struct {
	ID   string `json:"id"`
	Name string `json:"name"`
}

type langFile struct {
	Format string          `json:"format"`
	Code   string          `json:"code"`
	Name   string          `json:"name"`
	Texts  json.RawMessage `json:"texts"`
}

type skinFile struct {
	Format string            `json:"format"`
	ID     string            `json:"id"`
	Name   string            `json:"name"`
	Colors map[string]string `json:"colors"`
}

// reference is en.json: the keys in order and the English texts.
var reference = func() struct {
	keys    []string
	english map[string]string
} {
	raw, err := files.ReadFile("lang/en.json")
	if err != nil {
		panic(err)
	}

	var f langFile
	if err := json.Unmarshal(raw, &f); err != nil {
		panic(err)
	}

	keys, texts, err := orderedTexts(f.Texts)
	if err != nil {
		panic(err)
	}

	return struct {
		keys    []string
		english map[string]string
	}{keys, texts}
}()

// Keys returns the text keys in the order of en.json.
func Keys() []string { return append([]string(nil), reference.keys...) }

// English returns the English text of key.
func English(key string) string { return reference.english[key] }

// orderedTexts reads a JSON object of strings, keeping the order of its keys.
func orderedTexts(raw json.RawMessage) ([]string, map[string]string, error) {
	dec := json.NewDecoder(bytes.NewReader(raw))

	tok, err := dec.Token()
	if err != nil || tok != json.Delim('{') {
		return nil, nil, errors.New("texts is not an object")
	}

	var keys []string

	texts := map[string]string{}

	for dec.More() {
		tok, err := dec.Token()
		if err != nil {
			return nil, nil, err
		}

		key, _ := tok.(string)

		var value string
		if err := dec.Decode(&value); err != nil {
			return nil, nil, fmt.Errorf("texts.%s is not a string", key)
		}

		if _, dup := texts[key]; !dup {
			keys = append(keys, key)
		}

		texts[key] = value
	}

	return keys, texts, nil
}

// placeholders returns how many %s text has, or -1 when it has another
// format directive ("%%" is a percent sign and allowed).
func placeholders(text string) int {
	n := 0

	for i := 0; i < len(text); i++ {
		if text[i] != '%' {
			continue
		}

		if i+1 < len(text) && (text[i+1] == '%' || text[i+1] == 's') {
			if text[i+1] == 's' {
				n++
			}

			i++

			continue
		}

		return -1
	}

	return n
}

// Report is what a check of a language file found.
type Report struct {
	Code       string   `json:"code"`
	Name       string   `json:"name"`
	Translated int      `json:"translated"`
	Total      int      `json:"total"`
	Missing    []string `json:"missing"`
	Unknown    []string `json:"unknown"`
	Problems   []string `json:"problems"`
}

// ErrBadFile is returned, wrapped, for a file that cannot be used at all.
var ErrBadFile = errors.New("assets: bad file")

func bad(format string, args ...any) error {
	return fmt.Errorf("%w: %s", ErrBadFile, fmt.Sprintf(format, args...))
}

// CheckLanguage reads a language file. It returns the file as it is stored:
// only known keys, in the order of en.json, without empty texts. Texts with
// other placeholders than the English ones, or too long, are problems and
// make the file unusable, so a person fixes them before the station shows a
// broken line.
func CheckLanguage(raw []byte) ([]byte, Report, error) {
	var rep Report

	if len(raw) > MaxFile {
		return nil, rep, bad("the file is larger than %d KiB", MaxFile>>10)
	}

	var f langFile
	if err := json.Unmarshal(raw, &f); err != nil {
		return nil, rep, bad("not JSON: %v", err)
	}

	if f.Format != LangFormat {
		return nil, rep, bad("format must be %q", LangFormat)
	}

	if !ValidLangCode(f.Code) {
		return nil, rep, bad("code %q is not a language code such as fr or pt-br", f.Code)
	}

	name := strings.TrimSpace(f.Name)
	if name == "" || utf8.RuneCountInString(name) > 40 || !utf8.ValidString(name) {
		return nil, rep, bad("name must be 1 to 40 characters")
	}

	keys, texts, err := orderedTexts(f.Texts)
	if err != nil {
		return nil, rep, bad("%v", err)
	}

	rep.Code, rep.Name, rep.Total = f.Code, name, len(reference.keys)
	rep.Missing, rep.Unknown, rep.Problems = []string{}, []string{}, []string{}

	for _, k := range keys {
		if _, known := reference.english[k]; !known {
			rep.Unknown = append(rep.Unknown, k)
		}
	}

	out := map[string]string{}

	for _, k := range reference.keys {
		text, ok := texts[k]
		if !ok || strings.TrimSpace(text) == "" {
			rep.Missing = append(rep.Missing, k)

			continue
		}

		switch {
		case !utf8.ValidString(text):
			rep.Problems = append(rep.Problems, k+": not UTF-8")
		case len(text) > maxText:
			rep.Problems = append(rep.Problems, fmt.Sprintf("%s: longer than %d bytes", k, maxText))
		case placeholders(text) != placeholders(reference.english[k]):
			rep.Problems = append(rep.Problems,
				fmt.Sprintf("%s: needs %d × %%s like the English text, and no other %% directive", k,
					placeholders(reference.english[k])))
		default:
			out[k] = text
			rep.Translated++
		}
	}

	if len(rep.Problems) > 0 {
		return nil, rep, bad("%d text(s) cannot be used", len(rep.Problems))
	}

	return encodeLanguage(f.Code, name, out), rep, nil
}

// encodeLanguage writes a language file with the keys in reference order.
func encodeLanguage(code, name string, texts map[string]string) []byte {
	var b bytes.Buffer

	enc := func(v any) string {
		raw, _ := json.Marshal(v)

		return string(raw)
	}

	fmt.Fprintf(&b, "{\n  \"format\": %s,\n  \"code\": %s,\n  \"name\": %s,\n  \"texts\": {", enc(LangFormat),
		enc(code), enc(name))

	first := true

	for _, k := range reference.keys {
		text, ok := texts[k]
		if !ok {
			continue
		}

		if !first {
			b.WriteString(",")
		}

		first = false

		fmt.Fprintf(&b, "\n    %s: %s", enc(k), enc(text))
	}

	b.WriteString("\n  }\n}\n")

	return b.Bytes()
}

// CheckSkin reads a skin file and returns it as it is stored.
func CheckSkin(raw []byte) ([]byte, Info, error) {
	var info Info

	if len(raw) > MaxFile {
		return nil, info, bad("the file is larger than %d KiB", MaxFile>>10)
	}

	var f skinFile
	if err := json.Unmarshal(raw, &f); err != nil {
		return nil, info, bad("not JSON: %v", err)
	}

	if f.Format != SkinFormat {
		return nil, info, bad("format must be %q", SkinFormat)
	}

	if !ValidSkinID(f.ID) {
		return nil, info, bad("id %q: use a-z, 0-9, _ and -, up to 32", f.ID)
	}

	name := strings.TrimSpace(f.Name)
	if name == "" || utf8.RuneCountInString(name) > 40 {
		return nil, info, bad("name must be 1 to 40 characters")
	}

	colors := map[string]string{}

	for k, v := range f.Colors {
		known := false

		for _, c := range Colors {
			known = known || c == k
		}

		if !known {
			return nil, info, bad("unknown colour %q; known are %s", k, strings.Join(Colors, ", "))
		}

		if !hexColor.MatchString(v) {
			return nil, info, bad("colour %s: %q is not #RRGGBB", k, v)
		}

		colors[k] = strings.ToUpper(v)
	}

	// Colours left out come from the default skin on the station.
	var b bytes.Buffer

	enc := func(v any) string {
		raw, _ := json.Marshal(v)

		return string(raw)
	}

	fmt.Fprintf(&b, "{\n  \"format\": %s,\n  \"id\": %s,\n  \"name\": %s,\n  \"colors\": {", enc(SkinFormat),
		enc(f.ID), enc(name))

	first := true

	for _, c := range Colors {
		v, ok := colors[c]
		if !ok {
			continue
		}

		if !first {
			b.WriteString(",")
		}

		first = false

		fmt.Fprintf(&b, "\n    %s: %s", enc(c), enc(v))
	}

	b.WriteString("\n  }\n}\n")

	return b.Bytes(), Info{ID: f.ID, Name: name}, nil
}

// SkinColors returns the colours of a stored or built-in skin file.
func SkinColors(raw []byte) map[string]string {
	var f skinFile

	_ = json.Unmarshal(raw, &f)

	return f.Colors
}

// Rev is the revision of a file: the station loads a file again when it
// changes.
func Rev(raw []byte) string {
	sum := sha256.Sum256(raw)

	return hex.EncodeToString(sum[:8])
}

// Builtin languages and skins, as the firmware has them compiled in.

// BuiltinLanguages lists the built-in languages, English first.
func BuiltinLanguages() []Info {
	var out []Info

	entries, _ := fs.ReadDir(files, "lang")
	for _, e := range entries {
		raw, _ := files.ReadFile("lang/" + e.Name())

		var f langFile
		if json.Unmarshal(raw, &f) == nil {
			out = append(out, Info{ID: f.Code, Name: f.Name})
		}
	}

	sort.Slice(out, func(i, j int) bool { return out[i].ID == "en" || (out[j].ID != "en" && out[i].ID < out[j].ID) })

	return out
}

// BuiltinLanguage returns the built-in file of code.
func BuiltinLanguage(code string) ([]byte, bool) {
	if !ValidLangCode(code) {
		return nil, false
	}

	raw, err := files.ReadFile("lang/" + code + ".json")

	return raw, err == nil
}

// BuiltinSkins lists the built-in skins, the default first.
func BuiltinSkins() []Info {
	var out []Info

	entries, _ := fs.ReadDir(files, "skins")
	for _, e := range entries {
		raw, _ := files.ReadFile("skins/" + e.Name())

		var f skinFile
		if json.Unmarshal(raw, &f) == nil {
			out = append(out, Info{ID: f.ID, Name: f.Name})
		}
	}

	sort.Slice(out, func(i, j int) bool {
		return out[i].ID == DefaultSkin || (out[j].ID != DefaultSkin && out[i].ID < out[j].ID)
	})

	return out
}

// BuiltinSkin returns the built-in file of id.
func BuiltinSkin(id string) ([]byte, bool) {
	if !ValidSkinID(id) {
		return nil, false
	}

	raw, err := files.ReadFile("skins/" + id + ".json")

	return raw, err == nil
}
