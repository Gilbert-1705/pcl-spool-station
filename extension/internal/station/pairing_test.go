package station

import (
	"context"
	"net/http"
	"net/http/httptest"
	"strings"
	"testing"
	"time"

	"github.com/prusa3d/prusa-connect/sdk/routesapi"
)

const newStation = "st_aaaaaaaaaaaa"

var newKey = strings.Repeat("b2", 32)

// doAs sends a request as the given person.
func (r *rig) doAs(principal, method, path, body string) (int, string) {
	r.t.Helper()

	req := httptest.NewRequest(method, path, strings.NewReader(body))
	if body != "" {
		req.Header.Set("Content-Type", "application/json")
	}

	inner, err := routesapi.Request{Method: http.MethodGet, Path: "/", Principal: principal}.HTTP(context.Background())
	if err != nil {
		r.t.Fatal(err)
	}

	rec := httptest.NewRecorder()
	r.h.ServeHTTP(rec, req.WithContext(inner.Context()))

	return rec.Code, rec.Body.String()
}

func TestPairingWithTheCodeOnTheStation(t *testing.T) {
	r := newRig(t)
	hello := map[string]any{"station": newStation, "key": newKey, "pair_code": "482913", "firmware": "0.3.0"}

	// Not paired: hello offers pairing and answers nothing else.
	if code, out := r.do("POST", "/device/v1/hello", hello); code != 403 || out["code"] != CodePairingRequired {
		t.Fatalf("hello unpaired: %d %v", code, out)
	}

	// Nothing else speaks for it yet.
	if code, out := r.do("POST", "/device/v1/state", map[string]any{"station": newStation, "key": newKey, "gross_g": 1}); code != 403 ||
		out["code"] != CodePairingRequired {
		t.Fatalf("state unpaired: %d %v", code, out)
	}

	// The page lists it as pending, without key or code.
	_, list := r.raw("GET", "/stations", "")
	if !strings.Contains(list, `"state":"pending"`) || strings.Contains(list, "482913") || strings.Contains(list, newKey) {
		t.Fatalf("stations: %s", list)
	}

	// A wrong code is refused.
	if code, out := r.raw("POST", "/stations/"+newStation+"/pair", `{"code":"000000"}`); code != 400 ||
		!strings.Contains(out, CodeWrongPairingCode) {
		t.Fatalf("wrong code: %d %s", code, out)
	}

	// The right one pairs it.
	if code, out := r.raw("POST", "/stations/"+newStation+"/pair", `{"code":"482913"}`); code != 200 ||
		!strings.Contains(out, `"state":"paired"`) || !strings.Contains(out, `"paired_by_you":true`) {
		t.Fatalf("pair: %d %s", code, out)
	}

	// Only the hash is stored.
	if stored := string(r.store.m["pair/"+newStation]); strings.Contains(stored, newKey) || !strings.Contains(stored, "key_hash") {
		t.Fatalf("stored: %s", stored)
	}

	if code, out := r.do("POST", "/device/v1/hello", hello); code != 200 || out["station"] != newStation {
		t.Fatalf("hello paired: %d %v", code, out)
	}

	// Another key for the same station is refused, also with a code.
	other := map[string]any{"station": newStation, "key": strings.Repeat("1", 64), "pair_code": "111111"}
	if code, out := r.do("POST", "/device/v1/hello", other); code != 403 || out["code"] != CodeKeyRefused {
		t.Fatalf("other key: %d %v", code, out)
	}

	if code, out := r.do("POST", "/device/v1/state", map[string]any{"station": newStation, "key": strings.Repeat("1", 64), "gross_g": 1}); code != 403 ||
		out["code"] != CodeKeyRefused {
		t.Fatalf("state other key: %d %v", code, out)
	}

	// Paired already: the page cannot pair it again.
	if code, _ := r.raw("POST", "/stations/"+newStation+"/pair", `{"code":"482913"}`); code != 409 {
		t.Fatalf("pair twice: %d", code)
	}
}

func TestFiveWrongCodesBlockPairingAndBurnTheCode(t *testing.T) {
	r := newRig(t)
	hello := map[string]any{"station": newStation, "key": newKey, "pair_code": "482913"}
	r.do("POST", "/device/v1/hello", hello)

	// Saying hello again with the same code keeps the count.
	for i := 0; i < 5; i++ {
		r.raw("POST", "/stations/"+newStation+"/pair", `{"code":"000001"}`)
		r.do("POST", "/device/v1/hello", hello)
	}

	if code, out := r.raw("POST", "/stations/"+newStation+"/pair", `{"code":"482913"}`); code != 429 ||
		!strings.Contains(out, CodePairingLocked) {
		t.Fatalf("after five wrong codes: %d %s", code, out)
	}

	// The station is told to show a new code; the old one is not taken.
	if _, out := r.do("POST", "/device/v1/hello", hello); out["params"].(map[string]any)["new_code"] != true {
		t.Fatalf("old code: %v", out)
	}

	hello["pair_code"] = "730154"
	if _, out := r.do("POST", "/device/v1/hello", hello); out["params"].(map[string]any)["new_code"] != false {
		t.Fatalf("new code: %v", out)
	}

	// Still blocked for ten minutes, then the new code pairs.
	if code, _ := r.raw("POST", "/stations/"+newStation+"/pair", `{"code":"730154"}`); code != 429 {
		t.Fatalf("during lockout: %d", code)
	}

	r.now = r.now.Add(pairLockFor + time.Minute)
	r.do("POST", "/device/v1/hello", hello)

	if code, out := r.raw("POST", "/stations/"+newStation+"/pair", `{"code":"730154"}`); code != 200 {
		t.Fatalf("after lockout: %d %s", code, out)
	}
}

func TestPairingRequestExpires(t *testing.T) {
	r := newRig(t)
	r.do("POST", "/device/v1/hello", map[string]any{"station": newStation, "key": newKey, "pair_code": "482913"})
	r.now = r.now.Add(pairFor + time.Minute)

	if code, out := r.raw("POST", "/stations/"+newStation+"/pair", `{"code":"482913"}`); code != 404 {
		t.Fatalf("after ten minutes: %d %s", code, out)
	}
}

func TestOnlyThePersonWhoPairedCanUnpair(t *testing.T) {
	r := newRig(t)

	if code, out := r.doAs("user:other", "DELETE", "/stations/"+st+"/pair", ""); code != 403 || !strings.Contains(out, CodeNotYourPairing) {
		t.Fatalf("other person: %d %s", code, out)
	}

	if code, out := r.raw("DELETE", "/stations/"+st+"/pair", ""); code != 200 || !strings.Contains(out, `"state":"none"`) {
		t.Fatalf("unpair: %d %s", code, out)
	}

	if code, out := r.do("POST", "/device/v1/state", map[string]any{"station": st, "gross_g": 1}); code != 403 || out["code"] != CodePairingRequired {
		t.Fatalf("after unpair: %d %v", code, out)
	}
}

func TestHelloNeedsAWellFormedKey(t *testing.T) {
	r := newRig(t)

	for _, key := range []string{"", "abc", strings.ToUpper(testKey), testKey + "0"} {
		if code, _ := r.do("POST", "/device/v1/hello", map[string]any{"station": st, "key": key}); code != 400 {
			t.Fatalf("key %q: %d", key, code)
		}
	}
}
