package station

import (
	"context"
	"errors"
	"net/http"
	"strings"
	"testing"
	"time"

	"github.com/gilbert-1705/pcl-spool-station/internal/materials"
)

// deadStore is a record store that answers nothing, as on a host that
// declares no record backend.
type deadStore struct{}

var errNoStore = errors.New("stateapi: state.list: wirerpc: -32601: this server serves no records")

func (deadStore) Get(context.Context, string) ([]byte, error)    { return nil, errNoStore }
func (deadStore) Put(context.Context, string, []byte) error      { return errNoStore }
func (deadStore) Delete(context.Context, string) error           { return errNoStore }
func (deadStore) List(context.Context, string) ([]string, error) { return nil, errNoStore }

// TestAFailingStoreIsNamed checks that a record store that does not answer is
// reported as such, with its own code and 503, and that the host's wire error
// stays out of the answer.
func TestAFailingStoreIsNamed(t *testing.T) {
	r := &rig{t: t, fake: newFake(), now: time.Date(2026, 12, 13, 2, 0, 0, 0, time.UTC)}
	r.svc = New(materials.New(r.fake), deadStore{}, func() time.Time { return r.now })
	r.h = r.svc.Handler()

	for _, c := range []struct{ method, path string }{
		{http.MethodGet, "/stations"},
		{http.MethodGet, "/assets"},
	} {
		code, body := r.do(c.method, c.path, nil)
		if code != http.StatusServiceUnavailable || body["code"] != CodeStoreUnavailable {
			t.Errorf("%s %s = %d %v, want 503 %s", c.method, c.path, code, body["code"], CodeStoreUnavailable)
		}

		if d, _ := body["detail"].(string); strings.Contains(d, "wirerpc") {
			t.Errorf("%s %s leaks the host's error: %q", c.method, c.path, d)
		}
	}

	code, body := r.do(http.MethodPost, "/stations/"+st+"/pair", map[string]any{"code": "123456"})
	if code == http.StatusOK {
		t.Errorf("pairing without a store = %d %v, want a refusal", code, body)
	}
}
