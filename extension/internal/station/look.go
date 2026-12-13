package station

import (
	"context"
	"errors"
	"io"
	"net/http"
	"sort"
	"strings"

	"github.com/gilbert-1705/pcl-spool-station/internal/assets"
)

// Languages and skins: built into the firmware, or uploaded on the page and
// kept as records "lang/<code>" and "skin/<id>". An uploaded file for a
// built-in code replaces the built-in one.

// Prefs are the language and skin of a station, with the revision of the file
// the station has to load (empty: the built-in one).
type Prefs struct {
	Lang    string `json:"lang"`
	LangRev string `json:"lang_rev"`
	Skin    string `json:"skin"`
	SkinRev string `json:"skin_rev"`
}

func (s *Service) uploaded(ctx context.Context, kind, id string) ([]byte, bool) {
	raw, err := s.store.Get(ctx, kind+"/"+id)

	return raw, err == nil && len(raw) > 0
}

func (s *Service) knownLanguage(ctx context.Context, code string) bool {
	if _, ok := assets.BuiltinLanguage(code); ok {
		return true
	}

	_, ok := s.uploaded(ctx, "lang", code)

	return ok
}

// pickLanguage finds a known language for what a station sends: "de-DE"
// becomes "de" unless a file for "de-de" exists.
func (s *Service) pickLanguage(ctx context.Context, code string) (string, bool) {
	c := strings.ToLower(strings.TrimSpace(code))
	if s.knownLanguage(ctx, c) {
		return c, true
	}

	if i := strings.IndexByte(c, '-'); i > 0 && s.knownLanguage(ctx, c[:i]) {
		return c[:i], true
	}

	return "", false
}

func (s *Service) knownSkin(ctx context.Context, id string) bool {
	if _, ok := assets.BuiltinSkin(id); ok {
		return true
	}

	_, ok := s.uploaded(ctx, "skin", id)

	return ok
}

// prefsOf resolves a station's choice. A language or skin that was deleted
// since falls back to English or the default skin.
func (s *Service) prefsOf(ctx context.Context, rec Record) Prefs {
	p := Prefs{Lang: rec.Lang, Skin: rec.Skin}

	if raw, ok := s.uploaded(ctx, "lang", p.Lang); ok {
		p.LangRev = assets.Rev(raw)
	} else if _, ok := assets.BuiltinLanguage(p.Lang); !ok {
		p.Lang = "en"
	}

	if raw, ok := s.uploaded(ctx, "skin", p.Skin); ok {
		p.SkinRev = assets.Rev(raw)
	} else if _, ok := assets.BuiltinSkin(p.Skin); !ok {
		p.Skin = assets.DefaultSkin
	}

	return p
}

// AssetView is a language or skin as the page lists it.
type AssetView struct {
	ID         string            `json:"id"`
	Name       string            `json:"name"`
	Builtin    bool              `json:"builtin"`
	Uploaded   bool              `json:"uploaded"`
	Translated int               `json:"translated,omitempty"`
	Total      int               `json:"total,omitempty"`
	Colors     map[string]string `json:"colors,omitempty"`
}

func (s *Service) listAssets(ctx context.Context) (langs, skins []AssetView, err error) {
	byID := map[string]*AssetView{}

	for _, l := range assets.BuiltinLanguages() {
		raw, _ := assets.BuiltinLanguage(l.ID)
		_, rep, _ := assets.CheckLanguage(raw)
		byID["lang/"+l.ID] = &AssetView{ID: l.ID, Name: l.Name, Builtin: true, Translated: rep.Translated,
			Total: rep.Total}
	}

	for _, sk := range assets.BuiltinSkins() {
		raw, _ := assets.BuiltinSkin(sk.ID)
		byID["skin/"+sk.ID] = &AssetView{ID: sk.ID, Name: sk.Name, Builtin: true, Colors: assets.SkinColors(raw)}
	}

	for _, kind := range []string{"lang", "skin"} {
		keys, err := s.store.List(ctx, kind+"/")
		if err != nil {
			return nil, nil, err
		}

		for _, k := range keys {
			raw, err := s.store.Get(ctx, k)
			if err != nil {
				continue
			}

			v := byID[k]
			if v == nil {
				v = &AssetView{ID: strings.TrimPrefix(k, kind+"/")}
				byID[k] = v
			}

			v.Uploaded = true

			if kind == "lang" {
				if _, rep, err := assets.CheckLanguage(raw); err == nil {
					v.Name, v.Translated, v.Total = rep.Name, rep.Translated, rep.Total
				}
			} else if _, info, err := assets.CheckSkin(raw); err == nil {
				v.Name, v.Colors = info.Name, assets.SkinColors(raw)
			}
		}
	}

	langs, skins = []AssetView{}, []AssetView{}

	for k, v := range byID {
		if strings.HasPrefix(k, "lang/") {
			langs = append(langs, *v)
		} else {
			skins = append(skins, *v)
		}
	}

	order := func(list []AssetView, first string) {
		sort.Slice(list, func(i, j int) bool {
			if (list[i].ID == first) != (list[j].ID == first) {
				return list[i].ID == first
			}

			return strings.ToLower(list[i].Name) < strings.ToLower(list[j].Name)
		})
	}
	order(langs, "en")
	order(skins, assets.DefaultSkin)

	return langs, skins, nil
}

// ---- device ----

func (s *Service) deviceAssets(w http.ResponseWriter, r *http.Request) {
	langs, skins, err := s.listAssets(r.Context())
	if err != nil {
		problem(w, http.StatusServiceUnavailable, CodeBadRequest, "The languages could not be read", err.Error(), nil)

		return
	}

	type lang struct {
		Code string `json:"code"`
		Name string `json:"name"`
	}

	type skin struct {
		ID   string `json:"id"`
		Name string `json:"name"`
	}

	out := struct {
		Languages []lang `json:"languages"`
		Skins     []skin `json:"skins"`
	}{[]lang{}, []skin{}}

	for _, l := range langs {
		out.Languages = append(out.Languages, lang{l.ID, l.Name})
	}

	for _, sk := range skins {
		out.Skins = append(out.Skins, skin{sk.ID, sk.Name})
	}

	answer(w, http.StatusOK, out)
}

// file answers a language or skin file: the uploaded one, else the built-in.
func (s *Service) file(w http.ResponseWriter, r *http.Request, kind, id string) {
	raw, ok := s.uploaded(r.Context(), kind, id)
	if !ok {
		if kind == "lang" {
			raw, ok = assets.BuiltinLanguage(id)
		} else {
			raw, ok = assets.BuiltinSkin(id)
		}
	}

	if !ok {
		problem(w, http.StatusNotFound, CodeUnknownAsset, "No such language or skin", id, nil)

		return
	}

	w.Header().Set("Content-Type", "application/json; charset=utf-8")
	w.Header().Set("ETag", `"`+assets.Rev(raw)+`"`)
	// raw is JSON the module checked and wrote itself, served as JSON with
	// nosniff (see guard); no HTML is ever built from it.
	_, _ = w.Write(raw) // nosemgrep: go.lang.security.audit.xss.no-direct-write-to-responsewriter.no-direct-write-to-responsewriter
}

func (s *Service) deviceLanguage(w http.ResponseWriter, r *http.Request) {
	s.file(w, r, "lang", r.PathValue("code"))
}

func (s *Service) deviceSkin(w http.ResponseWriter, r *http.Request) {
	s.file(w, r, "skin", r.PathValue("id"))
}

type prefsIn struct {
	Station string  `json:"station"`
	Key     string  `json:"key"`
	Lang    *string `json:"lang"`
	Skin    *string `json:"skin"`
}

// setPrefs changes a record's language or skin after checking them.
func (s *Service) setPrefs(ctx context.Context, rec *Record, lang, skin *string) error {
	if lang != nil {
		if !s.knownLanguage(ctx, *lang) {
			return errUnknownAsset
		}

		rec.Lang = *lang
	}

	if skin != nil {
		if !s.knownSkin(ctx, *skin) {
			return errUnknownAsset
		}

		rec.Skin = *skin
	}

	return nil
}

var errUnknownAsset = errors.New("station: unknown language or skin")

func (s *Service) devicePrefs(w http.ResponseWriter, r *http.Request) {
	var in prefsIn
	if !decode(w, r, &in) {
		return
	}

	if !s.authStation(w, r, in.Station, in.Key) {
		return
	}

	rec, err := s.record(r.Context(), in.Station)
	if err != nil {
		problem(w, http.StatusNotFound, CodeUnknownStation, "Say hello first", in.Station, nil)

		return
	}

	if err := s.setPrefs(r.Context(), &rec, in.Lang, in.Skin); err != nil {
		problem(w, http.StatusNotFound, CodeUnknownAsset, "No such language or skin", "", nil)

		return
	}

	if err := s.putJSON(r.Context(), "station/"+rec.ID, rec); err != nil {
		problem(w, http.StatusServiceUnavailable, CodeBadRequest, "The station could not be stored", err.Error(), nil)

		return
	}

	answer(w, http.StatusOK, s.prefsOf(r.Context(), rec))
}

// ---- page ----

func (s *Service) pageAssets(w http.ResponseWriter, r *http.Request) {
	langs, skins, err := s.listAssets(r.Context())
	if err != nil {
		problem(w, http.StatusServiceUnavailable, CodeBadRequest, "The languages could not be read", err.Error(), nil)

		return
	}

	answer(w, http.StatusOK, map[string]any{"languages": langs, "skins": skins, "keys": len(assets.Keys())})
}

func readFile(w http.ResponseWriter, r *http.Request) ([]byte, bool) {
	if !jsonBody(w, r) {
		return nil, false
	}

	raw, err := io.ReadAll(io.LimitReader(r.Body, assets.MaxFile+1))
	if err != nil {
		badRequest(w, err.Error())

		return nil, false
	}

	return raw, true
}

func (s *Service) pageGetLanguage(w http.ResponseWriter, r *http.Request) {
	s.file(w, r, "lang", r.PathValue("code"))
}

func (s *Service) pageGetSkin(w http.ResponseWriter, r *http.Request) {
	s.file(w, r, "skin", r.PathValue("id"))
}

func (s *Service) pagePutLanguage(w http.ResponseWriter, r *http.Request) {
	raw, ok := readFile(w, r)
	if !ok {
		return
	}

	// The report is filled as far as the check got, also when it fails: its
	// problems tell the page which texts to fix. It is a value, never nil.
	stored, rep, err := assets.CheckLanguage(raw)
	problems := rep.Problems

	if err != nil {
		problem(w, http.StatusBadRequest, CodeBadFile, "The language file cannot be used",
			strings.TrimPrefix(err.Error(), assets.ErrBadFile.Error()+": "), map[string]any{"problems": problems})

		return
	}

	if rep.Code != r.PathValue("code") {
		badRequest(w, "the file is for "+rep.Code+", not "+r.PathValue("code"))

		return
	}

	if err := s.store.Put(r.Context(), "lang/"+rep.Code, stored); err != nil {
		problem(w, http.StatusServiceUnavailable, CodeBadRequest, "The file could not be stored", err.Error(), nil)

		return
	}

	answer(w, http.StatusOK, rep)
}

func (s *Service) pagePutSkin(w http.ResponseWriter, r *http.Request) {
	raw, ok := readFile(w, r)
	if !ok {
		return
	}

	stored, info, err := assets.CheckSkin(raw)
	if err != nil {
		problem(w, http.StatusBadRequest, CodeBadFile, "The skin file cannot be used",
			strings.TrimPrefix(err.Error(), assets.ErrBadFile.Error()+": "), nil)

		return
	}

	if info.ID != r.PathValue("id") {
		badRequest(w, "the file is for "+info.ID+", not "+r.PathValue("id"))

		return
	}

	if err := s.store.Put(r.Context(), "skin/"+info.ID, stored); err != nil {
		problem(w, http.StatusServiceUnavailable, CodeBadRequest, "The file could not be stored", err.Error(), nil)

		return
	}

	answer(w, http.StatusOK, info)
}

// pageDelete removes an uploaded file. A built-in language or skin then is
// the built-in one again; stations that used another fall back.
func (s *Service) pageDelete(kind string) http.HandlerFunc {
	return func(w http.ResponseWriter, r *http.Request) {
		id := r.PathValue("id")
		if kind == "lang" {
			id = r.PathValue("code")
		}

		if _, ok := s.uploaded(r.Context(), kind, id); !ok {
			problem(w, http.StatusNotFound, CodeUnknownAsset, "Nothing uploaded under this name", id, nil)

			return
		}

		if err := s.store.Delete(r.Context(), kind+"/"+id); err != nil {
			problem(w, http.StatusServiceUnavailable, CodeBadRequest, "The file could not be deleted", err.Error(), nil)

			return
		}

		w.WriteHeader(http.StatusNoContent)
	}
}
