package station

import (
	"net/http"
	"net/http/httptest"
	"strings"
	"testing"
)

// Requests that did not come through the host carry no person and are
// refused on every route, before any handler reads the body.
func TestARequestWithoutAPersonIsRefused(t *testing.T) {
	r := newRig(t)

	for _, c := range []struct{ method, path, body string }{
		{"GET", "/stations", ""},
		{"PATCH", "/stations/" + st, `{"name":"x"}`},
		{"DELETE", "/stations/" + st + "/select", ""},
		{"PUT", "/skins/ocean", `{"format":"pss-skin/1","id":"ocean","name":"Ocean","colors":{"accent":"#1e88e5"}}`},
		{"DELETE", "/empty-weights/ew_00", ""},
		{"POST", "/device/v1/state", `{"station":"` + st + `","key":"` + testKey + `","gross_g":1}`},
	} {
		req := httptest.NewRequest(c.method, c.path, strings.NewReader(c.body))
		req.Header.Set("Content-Type", "application/json")

		rec := httptest.NewRecorder()
		r.h.ServeHTTP(rec, req)

		if rec.Code != http.StatusForbidden || !strings.Contains(rec.Body.String(), CodeNoPerson) {
			t.Errorf("%s %s: %d %s", c.method, c.path, rec.Code, rec.Body.String())
		}
	}
}

// Changing a station (its name, look or selection) is for the person who
// paired it, as unpairing and firmware updates are.
func TestOnlyThePersonWhoPairedChangesTheStation(t *testing.T) {
	r := newRig(t)
	r.do("POST", "/device/v1/hello", map[string]any{"station": st})

	for _, c := range []struct{ method, path, body string }{
		{"PATCH", "/stations/" + st, `{"name":"Not mine"}`},
		{"PATCH", "/stations/" + st, `{"lang":"de"}`},
		{"POST", "/stations/" + st + "/select", `{"kind":"spool","spool_id":7}`},
		{"DELETE", "/stations/" + st + "/select", ""},
		{"PUT", "/stations/" + st + "/firmware", ""},
		{"DELETE", "/stations/" + st + "/firmware", ""},
		{"DELETE", "/stations/" + st + "/pair", ""},
	} {
		code, out := r.doAs("user:other", c.method, c.path, c.body)
		if code != http.StatusForbidden || !strings.Contains(out, CodeNotYourPairing) {
			t.Errorf("other person %s %s: %d %s", c.method, c.path, code, out)
		}
	}

	// The page tells the other person why the controls are gone.
	if _, out := r.doAs("user:other", "GET", "/stations", ""); !strings.Contains(out, `"by_other":true`) ||
		strings.Contains(out, `"paired_by_you":true`) {
		t.Errorf("stations for another person: %s", out)
	}

	// The person who paired it may.
	if code, out := r.raw("PATCH", "/stations/"+st, `{"name":"Mine"}`); code != 200 {
		t.Errorf("rename by the pairer: %d %s", code, out)
	}

	if code, out := r.raw("POST", "/stations/"+st+"/select", `{"kind":"spool","spool_id":7}`); code != 202 {
		t.Errorf("select by the pairer: %d %s", code, out)
	}

	if code, out := r.raw("DELETE", "/stations/"+st+"/select", ""); code != 204 {
		t.Errorf("unselect by the pairer: %d %s", code, out)
	}

	if _, out := r.raw("GET", "/stations", ""); strings.Contains(out, `"by_other"`) {
		t.Errorf("stations for the pairer: %s", out)
	}
}

// A station nobody paired may be changed by anyone who operates the module,
// as anyone may pair it.
func TestAStationNotPairedMayBeChangedByAnyone(t *testing.T) {
	r := newRig(t)
	r.do("POST", "/device/v1/hello", map[string]any{"station": st})
	delete(r.store.m, "pair/"+st)

	if code, out := r.doAs("user:other", "PATCH", "/stations/"+st, `{"name":"Shared"}`); code != 200 {
		t.Errorf("rename: %d %s", code, out)
	}
}

func TestUnselectingAStationThatIsNotThereIs404(t *testing.T) {
	r := newRig(t)

	if code, out := r.raw("DELETE", "/stations/st_000000000000/select", ""); code != 404 ||
		!strings.Contains(out, CodeUnknownStation) {
		t.Errorf("%d %s", code, out)
	}
}

// Languages, skins and saved empty weights belong to all stations: anyone
// who operates the module may change them (docs/security-notes.md).
func TestSharedFilesAreForEveryoneWhoOperates(t *testing.T) {
	r := newRig(t)

	ocean := `{"format":"pss-skin/1","id":"ocean","name":"Ocean","colors":{"accent":"#1e88e5"}}`
	if code, out := r.doAs("user:other", "PUT", "/skins/ocean", ocean); code != 200 {
		t.Fatalf("upload: %d %s", code, out)
	}

	if code, out := r.doAs("user:third", "DELETE", "/skins/ocean", ""); code != 204 {
		t.Errorf("delete: %d %s", code, out)
	}
}

// The numbers a station sends stay within what a scale can weigh.
func TestStationNumbersHaveLimits(t *testing.T) {
	r := newRig(t)
	r.do("POST", "/device/v1/hello", map[string]any{"station": st})

	if code, out := r.do("POST", "/device/v1/state", map[string]any{"station": st, "gross_g": 1, "spool_id": -1}); code != 400 {
		t.Errorf("negative spool_id: %d %v", code, out)
	}

	// An overloaded or unplugged load cell keeps the station online; the live
	// weight is held to what a scale can show.
	for in, want := range map[float64]float64{50000: 20000, -9000: -2000, -3.5: -3.5} {
		if code, out := r.do("POST", "/device/v1/state", map[string]any{"station": st, "gross_g": in}); code != 200 {
			t.Errorf("state %v: %d %v", in, code, out)
		}

		_, list := r.do("GET", "/stations", nil)
		if got := list["stations"].([]any)[0].(map[string]any)["live"].(map[string]any)["gross_g"]; got != want {
			t.Errorf("live after %v: %v, want %v", in, got, want)
		}
	}

	base := func(k string, v any) map[string]any {
		m := map[string]any{"station": st, "material": "mat-1", "gross_g": 1200, "empty_g": 200, "full_g": 1000}
		m[k] = v

		return m
	}

	for _, body := range []map[string]any{
		base("empty_g", 2001),
		base("full_g", 20001),
		base("full_g", -1),
		base("location", -1),
		base("location", 1<<31),
		base("gross_g", 20001),
	} {
		if code, out := r.do("POST", "/device/v1/spools", body); code != 400 {
			t.Errorf("create %v: %d %v", body, code, out)
		}
	}

	if code, out := r.do("POST", "/device/v1/spools/1/weigh", map[string]any{"station": st, "gross_g": 20001}); code != 400 {
		t.Errorf("weigh: %d %v", code, out)
	}
}
