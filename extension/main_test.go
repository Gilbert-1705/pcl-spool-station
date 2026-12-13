package main

import (
	"context"
	"encoding/json"
	"net/http"
	"net/http/httptest"
	"os"
	"regexp"
	"strings"
	"testing"

	"github.com/prusa3d/prusa-connect/sdk/routesapi"
	"github.com/prusa3d/prusa-connect/sdk/wirerpc"

	"github.com/gilbert-1705/pcl-spool-station/internal/station"
)

func TestTheHostAcceptsTheRouteDescription(t *testing.T) {
	info, err := routesapi.Describe(wirerpc.Info{Name: name, Version: release, Contract: wirerpc.Contract}, openapi)
	if err != nil {
		t.Fatal(err)
	}

	if !info.Answers(routesapi.MethodServe) {
		t.Error("routes.serve not named")
	}
}

// Every route the handler serves is described, and every description has a
// route: a GET or POST to each described path must not answer 404 or 405 by
// the mux (a 400 or a problem from the handler is fine).
func TestEveryDescribedRouteIsServed(t *testing.T) {
	var doc struct {
		Paths map[string]map[string]json.RawMessage `json:"paths"`
	}

	if err := json.Unmarshal(openapi, &doc); err != nil {
		t.Fatal(err)
	}

	h := station.New(nil, nopStore{}, nil).Handler()
	param := regexp.MustCompile(`\{[^}]+\}`)

	for path, ops := range doc.Paths {
		for method := range ops {
			req := httptest.NewRequest(strings.ToUpper(method), param.ReplaceAllString(path, "1"), strings.NewReader("{"))
			rec := httptest.NewRecorder()

			func() {
				defer func() { _ = recover() }() // a nil Materials client may panic past the mux; routing is what counts.

				h.ServeHTTP(rec, req)
			}()

			if rec.Code == http.StatusNotFound && rec.Header().Get("Content-Type") == "text/plain; charset=utf-8" ||
				rec.Code == http.StatusMethodNotAllowed {
				t.Errorf("%s %s is described but not served (%d)", method, path, rec.Code)
			}
		}
	}
}

func TestManifestNamesWhatTheProcessNeeds(t *testing.T) {
	raw, err := os.ReadFile("module.yaml")
	if err != nil {
		t.Fatal(err)
	}

	m := string(raw)
	for _, want := range []string{
		"name: spool-station", "version: " + string(release), "license: MIT",
		"com.github.aux.prusa3d.materials", "calls:", "openapi: openapi.json",
	} {
		if !strings.Contains(m, want) {
			t.Errorf("module.yaml lacks %q", want)
		}
	}
}

type nopStore struct{}

func (nopStore) Get(context.Context, string) ([]byte, error)    { return nil, station.ErrNoRecord }
func (nopStore) Put(context.Context, string, []byte) error      { return nil }
func (nopStore) Delete(context.Context, string) error           { return nil }
func (nopStore) List(context.Context, string) ([]string, error) { return nil, nil }
