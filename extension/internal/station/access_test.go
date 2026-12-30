package station

import (
	"fmt"
	"net/http"
	"net/http/httptest"
	"strings"
	"testing"
	"time"
)

// Requests that did not come through the host carry no person and are
// refused on every route, before any handler reads the body.
func TestARequestWithoutAPersonIsRefused(t *testing.T) {
	r := newRig(t)

	for _, c := range []struct{ method, path, body string }{
		// The eight page routes named in the marketplace review.
		{"PATCH", "/stations/" + st, `{"name":"x"}`},
		{"POST", "/stations/" + st + "/select", `{"kind":"spool","spool_id":7}`},
		{"DELETE", "/stations/" + st + "/select", ""},
		{"PUT", "/languages/fr", `{}`},
		{"DELETE", "/languages/fr", ""},
		{"PUT", "/skins/ocean", `{"format":"pss-skin/1","id":"ocean","name":"Ocean","colors":{"accent":"#1e88e5"}}`},
		{"DELETE", "/skins/ocean", ""},
		{"DELETE", "/empty-weights/ew_00", ""},
		{"DELETE", "/stations/" + st, ""},
		// And every other route.
		{"GET", "/stations", ""},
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

	for _, body := range []map[string]any{
		{"station": st, "gross_g": 1, "spool_id": -1},
		{"station": st, "gross_g": 1 << 31},
		{"station": st, "gross_g": -(1 << 62)},
	} {
		if code, out := r.do("POST", "/device/v1/state", body); code != 400 {
			t.Errorf("state %v: %d %v", body, code, out)
		}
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

// The page may only choose a spool or material the person may see in
// Materials: the station opens it and may book weights to it.
func TestTheSelectionIsLookedUpInMaterials(t *testing.T) {
	r := newRig(t)
	r.do("POST", "/device/v1/hello", map[string]any{"station": st})

	for _, c := range []struct {
		body string
		code int
		want string
	}{
		{`{"kind":"spool","spool_id":999}`, 404, CodeUnknownSpool},
		{`{"kind":"material","material":"ffffffff-0000-4000-8000-000000000000"}`, 404, CodeUnknownSpool},
		{`{"kind":"material","material":"` + strings.Repeat("a", 65) + `"}`, 400, CodeBadRequest},
		{`{"kind":"spool","spool_id":7}`, 202, ""},
		{`{"kind":"material","material":"1aaca54a-431f-5601-adf5-85dd018f487f"}`, 202, ""},
	} {
		code, out := r.raw("POST", "/stations/"+st+"/select", c.body)
		if code != c.code || !strings.Contains(out, c.want) {
			t.Errorf("%s: %d %s", c.body, code, out)
		}
	}
}

// Stations that ask to be paired are noted so the page lists them; only so
// many may wait, and one not heard from for a day makes room.
func TestOnlySoManyStationsWaitToBePaired(t *testing.T) {
	r := newRig(t)
	key := strings.Repeat("b2", 32)
	hello := func(id string) (int, map[string]any) {
		return r.do("POST", "/device/v1/hello", map[string]any{"station": id, "key": key, "pair_code": "123456"})
	}

	waiting := func() int {
		n := 0

		for k := range r.store.m {
			if strings.HasPrefix(k, "station/") {
				if _, paired := r.store.m["pair/"+strings.TrimPrefix(k, "station/")]; !paired {
					n++
				}
			}
		}

		return n
	}

	for i := range maxUnpaired {
		if code, out := hello(fmt.Sprintf("st_%012x", 0xa00+i)); code != 403 || out["code"] != CodePairingRequired {
			t.Fatalf("station %d: %d %v", i, code, out)
		}
	}

	if code, out := hello("st_000000000fff"); code != 429 || out["code"] != CodeTooManyStations {
		t.Errorf("one more: %d %v", code, out)
	}

	if n := waiting(); n != maxUnpaired {
		t.Errorf("%d stations noted, want %d", n, maxUnpaired)
	}

	// A waiting station already listed still gets its code shown.
	if code, out := hello(fmt.Sprintf("st_%012x", 0xa00)); code != 403 || out["code"] != CodePairingRequired {
		t.Errorf("listed station: %d %v", code, out)
	}

	// Paired stations do not count.
	if code, _ := r.do("POST", "/device/v1/hello", map[string]any{"station": st}); code != 200 {
		t.Errorf("paired station: %d", code)
	}

	// A day later the others are forgotten when room is needed.
	r.now = r.now.Add(unpairedStale + time.Minute)

	if code, out := hello("st_000000000fff"); code != 403 || out["code"] != CodePairingRequired {
		t.Errorf("after a day: %d %v", code, out)
	}

	if n := waiting(); n != 1 {
		t.Errorf("%d stations wait after a day, want 1", n)
	}
}

// The page routes that change data check the person themselves too, not only through
// the handler around them.
func TestTheChangingPageRoutesCheckThePersonThemselves(t *testing.T) {
	r := newRig(t)

	for name, h := range map[string]http.HandlerFunc{
		"rename":         r.svc.pageRename,
		"select":         r.svc.pageSelect,
		"unselect":       r.svc.pageUnselect,
		"forget":         r.svc.pageForget,
		"put language":   r.svc.pagePutLanguage,
		"put skin":       r.svc.pagePutSkin,
		"delete":         r.svc.pageDelete("lang"),
		"delete skin":    r.svc.pageDelete("skin"),
		"delete empties": r.svc.pageDeleteEmpty,
	} {
		rec := httptest.NewRecorder()
		h(rec, httptest.NewRequest("POST", "/", strings.NewReader("{}")))

		if rec.Code != http.StatusForbidden || !strings.Contains(rec.Body.String(), CodeNoPerson) {
			t.Errorf("%s: %d %s", name, rec.Code, rec.Body.String())
		}
	}
}
