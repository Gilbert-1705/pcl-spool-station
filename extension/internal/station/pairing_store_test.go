package station

import (
	"context"
	"encoding/json"
	"fmt"
	"net/http"
	"strings"
	"testing"
	"time"

	"github.com/gilbert-1705/pcl-spool-station/internal/materials"
)

// flakyStore is a memStore whose reads of keys with a prefix fail.
type flakyStore struct {
	*memStore
	failing string
}

func (s *flakyStore) Get(ctx context.Context, key string) ([]byte, error) {
	if s.failing != "" && strings.HasPrefix(key, s.failing) {
		return nil, errNoStore
	}

	return s.memStore.Get(ctx, key)
}

func newFlakyRig(t *testing.T) (*rig, *flakyStore) {
	t.Helper()

	r := newRig(t)
	flaky := &flakyStore{memStore: r.store}
	r.svc = New(materials.New(r.fake), flaky, func() time.Time { return r.now })
	r.h = r.svc.Handler()

	if code, out := r.do("POST", "/device/v1/hello", map[string]any{"station": st, "firmware": "0.3.0"}); code != 200 {
		t.Fatalf("hello: %d %v", code, out)
	}

	return r, flaky
}

// A pairing that cannot be read is not "not paired": nobody may change the
// station, and the station is not told to pair again (it would make a new key).
func TestAnUnreadablePairingRefusesEveryone(t *testing.T) {
	for name, breakIt := range map[string]func(*rig, *flakyStore){
		"store does not answer": func(_ *rig, s *flakyStore) { s.failing = "pair/" },
		"broken JSON":           func(r *rig, _ *flakyStore) { r.store.m["pair/"+st] = []byte(`{"key_hash":`) },
		"no key hash":           func(r *rig, _ *flakyStore) { r.store.m["pair/"+st] = []byte(`{}`) },
	} {
		t.Run(name, func(t *testing.T) {
			r, flaky := newFlakyRig(t)
			breakIt(r, flaky)

			before := string(r.store.m["station/"+st])

			for _, c := range []struct{ method, path, body string }{
				{"PATCH", "/stations/" + st, `{"name":"Not mine"}`},
				{"POST", "/stations/" + st + "/select", `{"kind":"spool","spool_id":7}`},
				{"DELETE", "/stations/" + st + "/select", ""},
				{"POST", "/stations/" + st + "/pair", `{"code":"123456"}`},
				{"DELETE", "/stations/" + st + "/pair", ""},
				{"PUT", "/stations/" + st + "/firmware", ""},
				{"DELETE", "/stations/" + st + "/firmware", ""},
				{"DELETE", "/stations/" + st, ""},
				{"POST", "/device/v1/hello", `{"station":"` + st + `","key":"` + testKey + `","pair_code":"123456"}`},
				{"POST", "/device/v1/state", `{"station":"` + st + `","key":"` + testKey + `","gross_g":1}`},
			} {
				code, out := r.doAs("user:other", c.method, c.path, c.body)
				if code != http.StatusServiceUnavailable || !strings.Contains(out, CodeStoreUnavailable) {
					t.Errorf("%s %s: %d %s", c.method, c.path, code, out)
				}
			}

			if after := string(r.store.m["station/"+st]); after != before {
				t.Errorf("the station changed: %s, was %s", after, before)
			}

			if _, ok := r.store.m["pair/"+st]; !ok {
				t.Error("the pairing is gone")
			}

			// The page still lists it and says that its pairing is not known.
			if code, out := r.raw("GET", "/stations", ""); code != 200 || !strings.Contains(out, `"state":"unknown"`) {
				t.Errorf("stations: %d %s", code, out)
			}
		})
	}
}

// A paired station not heard from for a day is not forgotten when another
// one asks to be paired while pairings cannot be read.
func TestAPairedStationIsNotForgottenWhenItsPairingCannotBeRead(t *testing.T) {
	hello := map[string]any{"station": newStation, "key": newKey, "pair_code": "482913"}

	r, flaky := newFlakyRig(t)
	r.now = r.now.Add(unpairedStale + time.Hour)
	flaky.failing = "pair/" + st

	if code, out := r.do("POST", "/device/v1/hello", hello); code != 503 {
		t.Errorf("store does not answer: %d %v", code, out)
	}

	if _, ok := r.store.m["station/"+st]; !ok {
		t.Error("store does not answer: the paired station was forgotten")
	}

	// One damaged pairing does not keep new stations out for good.
	flaky.failing = ""
	r.store.m["pair/"+st] = []byte("not json")

	if code, out := r.do("POST", "/device/v1/hello", hello); code != 403 || out["code"] != CodePairingRequired {
		t.Errorf("damaged pairing: %d %v", code, out)
	}

	if _, ok := r.store.m["station/"+st]; !ok {
		t.Error("damaged pairing: the paired station was forgotten")
	}
}

// A station record that cannot be read is not written anew: its name and
// look would be lost. A damaged one is.
func TestAStationRecordThatCannotBeReadIsKept(t *testing.T) {
	r, flaky := newFlakyRig(t)

	if code, out := r.raw("PATCH", "/stations/"+st, `{"name":"Shelf"}`); code != 200 {
		t.Fatalf("rename: %d %s", code, out)
	}

	flaky.failing = "station/"

	if code, out := r.do("POST", "/device/v1/hello", map[string]any{"station": st}); code != 503 {
		t.Errorf("hello: %d %v", code, out)
	}

	flaky.failing = ""

	if code, out := r.do("POST", "/device/v1/hello", map[string]any{"station": st}); code != 200 || out["name"] != "Shelf" {
		t.Errorf("hello afterwards: %d %v", code, out)
	}

	r.store.m["station/"+st] = []byte(`{"id":`)

	if code, out := r.do("POST", "/device/v1/hello", map[string]any{"station": st}); code != 200 {
		t.Errorf("hello with a damaged record: %d %v", code, out)
	}
}

// A waiting station can be removed on the page, which frees its place.
func TestAWaitingStationCanBeForgotten(t *testing.T) {
	r := newRig(t)
	r.do("POST", "/device/v1/hello", map[string]any{"station": st})

	hello := func(id string) (int, map[string]any) {
		return r.do("POST", "/device/v1/hello", map[string]any{"station": id, "key": newKey, "pair_code": "123456"})
	}

	for i := range maxUnpaired {
		hello(fmt.Sprintf("st_%012x", 0xa00+i))
	}

	if code, _ := hello(newStation); code != 429 {
		t.Fatalf("one more: %d", code)
	}

	if code, out := r.doAs("user:other", "DELETE", "/stations/st_000000000a00", ""); code != 204 {
		t.Fatalf("forget: %d %s", code, out)
	}

	if code, out := hello(newStation); code != 403 || out["code"] != CodePairingRequired {
		t.Errorf("after one was removed: %d %v", code, out)
	}

	// A paired station and one that is not there are refused.
	if code, out := r.raw("DELETE", "/stations/"+st, ""); code != 409 || !strings.Contains(out, CodeAlreadyPaired) {
		t.Errorf("paired: %d %s", code, out)
	}

	for _, id := range []string{"st_000000000a00", "nonsense"} {
		if code, out := r.raw("DELETE", "/stations/"+id, ""); code != 404 || !strings.Contains(out, CodeUnknownStation) {
			t.Errorf("%s: %d %s", id, code, out)
		}
	}

	var rec Record
	if err := json.Unmarshal(r.store.m["station/"+st], &rec); err != nil || rec.ID != st {
		t.Errorf("the paired station: %v %v", rec, err)
	}
}
