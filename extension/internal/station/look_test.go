package station

import (
	"net/http"
	"net/http/httptest"
	"strings"
	"testing"
)

const french = `{"format":"pss-lang/1","code":"fr","name":"Français","texts":{"home_title":"Balance"}}`

func (r *rig) raw(method, path, body string) (int, string) {
	r.t.Helper()

	req := asPerson(r.t, httptest.NewRequest(method, path, strings.NewReader(body)))
	if body != "" {
		req.Header.Set("Content-Type", "application/json")
	}

	rec := httptest.NewRecorder()
	r.h.ServeHTTP(rec, req)

	return rec.Code, rec.Body.String()
}

func TestUploadedLanguageReachesTheStation(t *testing.T) {
	r := newRig(t)

	if code, out := r.do("POST", "/device/v1/hello", map[string]any{"station": st, "lang": "de", "skin": "mint"}); code != 200 ||
		out["lang"] != "de" || out["skin"] != "mint" || out["lang_rev"] != "" {
		t.Fatalf("hello %d %v", code, out)
	}

	// Unknown languages are refused until a file is uploaded.
	if code, out := r.do("PATCH", "/stations/"+st, map[string]any{"lang": "fr"}); code != 404 || out["code"] != CodeUnknownAsset {
		t.Fatalf("unknown language: %d %v", code, out)
	}

	if code, body := r.raw("PUT", "/languages/fr", french); code != 200 || !strings.Contains(body, `"translated":1`) {
		t.Fatalf("upload %d %s", code, body)
	}

	if code, _ := r.raw("PUT", "/languages/es", french); code != 400 {
		t.Fatalf("code in the path differs: %d", code)
	}

	if code, body := r.raw("PUT", "/languages/fr", strings.Replace(french, "Balance", "Balance %d", 1)); code != 400 ||
		!strings.Contains(body, CodeBadFile) {
		t.Fatalf("bad placeholder: %d %s", code, body)
	}

	// The page chooses French; the next state answer carries it with a rev.
	if code, _ := r.do("PATCH", "/stations/"+st, map[string]any{"lang": "fr", "skin": "voron_red"}); code != 200 {
		t.Fatal(code)
	}

	_, out := r.do("POST", "/device/v1/state", map[string]any{"station": st, "gross_g": 0})
	prefs, _ := out["prefs"].(map[string]any)
	if prefs["lang"] != "fr" || len(prefs["lang_rev"].(string)) != 16 || prefs["skin"] != "voron_red" ||
		prefs["skin_rev"] != "" {
		t.Fatalf("prefs %v", out)
	}

	if code, body := r.raw("GET", "/device/v1/languages/fr", ""); code != http.StatusOK || !strings.Contains(body, "Balance") {
		t.Fatalf("file %d %s", code, body)
	}

	_, list := r.do("GET", "/device/v1/assets", nil)
	if n := len(list["languages"].([]any)); n != 3 {
		t.Fatalf("languages %v", list)
	}

	// Deleting the file: the station falls back to English.
	if code, _ := r.raw("DELETE", "/languages/fr", ""); code != 204 {
		t.Fatal(code)
	}

	_, out = r.do("POST", "/device/v1/state", map[string]any{"station": st, "gross_g": 0})
	if prefs := out["prefs"].(map[string]any); prefs["lang"] != "en" {
		t.Fatalf("after delete %v", prefs)
	}

	if code, _ := r.raw("DELETE", "/languages/de", ""); code != 404 {
		t.Fatalf("built-in cannot be deleted: %d", code)
	}
}

func TestStationChoiceWinsOnlyWhenChangedOffline(t *testing.T) {
	r := newRig(t)

	r.do("POST", "/device/v1/hello", map[string]any{"station": st, "lang": "en"})
	r.do("PATCH", "/stations/"+st, map[string]any{"lang": "de"})

	// A plain hello keeps the page's choice.
	if _, out := r.do("POST", "/device/v1/hello", map[string]any{"station": st, "lang": "en"}); out["lang"] != "de" {
		t.Fatalf("plain hello %v", out)
	}

	// Chosen on the station while offline: the station wins.
	if _, out := r.do("POST", "/device/v1/hello", map[string]any{"station": st, "lang": "en", "skin": "mint",
		"prefs_changed": true}); out["lang"] != "en" || out["skin"] != "mint" {
		t.Fatalf("changed hello %v", out)
	}

	// On the station while online.
	if code, out := r.do("PATCH", "/device/v1/station", map[string]any{"station": st, "skin": "prusa_orange"}); code != 200 ||
		out["skin"] != "prusa_orange" || out["lang"] != "en" {
		t.Fatalf("device prefs %d %v", code, out)
	}

	if code, _ := r.do("PATCH", "/device/v1/station", map[string]any{"station": st, "skin": "nope"}); code != 404 {
		t.Fatalf("unknown skin %d", code)
	}
}

func TestSkinUploadAndList(t *testing.T) {
	r := newRig(t)

	ocean := `{"format":"pss-skin/1","id":"ocean","name":"Ocean","colors":{"accent":"#1e88e5"}}`
	if code, body := r.raw("PUT", "/skins/ocean", ocean); code != 200 {
		t.Fatalf("%d %s", code, body)
	}

	_, out := r.do("GET", "/assets", nil)
	skins := out["skins"].([]any)

	if len(skins) != 5 || skins[0].(map[string]any)["id"] != "prusa_pro" {
		t.Fatalf("skins %v", skins)
	}

	found := false

	for _, s := range skins {
		m := s.(map[string]any)
		if m["id"] == "ocean" {
			found = m["uploaded"] == true && m["colors"].(map[string]any)["accent"] == "#1E88E5"
		}
	}

	if !found {
		t.Fatalf("ocean %v", skins)
	}

	if code, _ := r.raw("PUT", "/skins/ocean", `{"format":"pss-skin/1","id":"ocean","name":"O","colors":{"accent":"blue"}}`); code != 400 {
		t.Fatal(code)
	}
}

func TestBodiesMustBeJSON(t *testing.T) {
	r := newRig(t)
	r.do("POST", "/device/v1/hello", map[string]any{"station": st})

	for _, c := range []struct{ method, path, body string }{
		{"POST", "/device/v1/hello", `{"station":"` + st + `"}`},
		{"PATCH", "/stations/" + st, `{"name":"x"}`},
		{"PUT", "/languages/fr", french},
	} {
		req := asPerson(t, httptest.NewRequest(c.method, c.path, strings.NewReader(c.body)))
		req.Header.Set("Content-Type", "text/plain")

		rec := httptest.NewRecorder()
		r.h.ServeHTTP(rec, req)

		if rec.Code != http.StatusUnsupportedMediaType {
			t.Errorf("%s %s as text/plain: %d", c.method, c.path, rec.Code)
		}

		if rec.Header().Get("X-Content-Type-Options") != "nosniff" || rec.Header().Get("Cache-Control") != "no-store" {
			t.Errorf("%s %s: headers %v", c.method, c.path, rec.Header())
		}
	}
}

func TestMaterialsOnlyAsAPerson(t *testing.T) {
	r := newRig(t)
	r.do("POST", "/device/v1/hello", map[string]any{"station": st})

	req := httptest.NewRequest("GET", "/device/v1/spools", nil)
	rec := httptest.NewRecorder()
	r.h.ServeHTTP(rec, req)

	if rec.Code != http.StatusForbidden {
		t.Fatalf("without a person: %d %s", rec.Code, rec.Body.String())
	}
}
