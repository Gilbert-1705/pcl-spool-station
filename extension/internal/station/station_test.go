package station

import (
	"bytes"
	"context"
	"encoding/base64"
	"encoding/hex"
	"encoding/json"
	"fmt"
	"net/http"
	"net/http/httptest"
	"sort"
	"strconv"
	"strings"
	"sync"
	"testing"
	"time"

	"github.com/prusa3d/prusa-connect/sdk/routesapi"

	"github.com/gilbert-1705/pcl-spool-station/internal/materials"
	"github.com/gilbert-1705/pcl-spool-station/internal/opt"
)

// fakeMaterials answers the Materials routes the station uses, from memory.
type fakeMaterials struct {
	mu     sync.Mutex
	spools []materials.Spool
	tools  map[string]*materials.Tool
	refuse map[string]int // "METHOD path" → status
	// toolRule makes the tool routes answer materials/TOOL_REFUSED with
	// these params, as Materials' tool rules do.
	toolRule map[string]any
	calls    []string
	nextID   int64
	material materials.Detail
}

func newFake() *fakeMaterials {
	slot := func(id string) *materials.Tool { return &materials.Tool{ID: id, Kind: "slot"} }

	return &fakeMaterials{
		nextID: 100,
		spools: []materials.Spool{
			{ID: 7, UUID: "3b0b6a52-6f3c-4c55-9c2e-61a8d1e3f7aa", MaterialUUID: "1aaca54a-431f-5601-adf5-85dd018f487f",
				MaterialName: "PLA Prusa Galaxy Black", BrandName: "Prusament", Class: "FFF", Type: "PLA",
				ColorRGBA: "#3D3E3DFF", Density: 1.24, DiameterUM: 1750, FullWeightG: 1193, EmptyWeightG: 193,
				RemainingWeightG: 1000, Location: "Shelf"},
			{ID: 8, UUID: "5e1c1a7e-0000-4000-8000-000000000008", MaterialUUID: "aaaaaaaa-0000-4000-8000-000000000001",
				MaterialName: "PETG Black", BrandName: "eSUN", Class: "FFF", Type: "PETG", ColorRGBA: "#000000FF",
				FullWeightG: 0, EmptyWeightG: 0, RemainingWeightG: 500},
		},
		tools: map[string]*materials.Tool{
			"head-0": {ID: "head-0", Kind: "head"}, "slot-1": slot("slot-1"), "slot-2": slot("slot-2"),
		},
		refuse: map[string]int{},
		material: materials.Detail{
			Row: materials.Row{UUID: "1aaca54a-431f-5601-adf5-85dd018f487f", Name: "PLA Prusa Galaxy Black", BrandName: "Prusament", Type: "PLA"},
			Material: &materials.MaterialFields{
				UUID: "1aaca54a-431f-5601-adf5-85dd018f487f", Name: "PLA Prusa Galaxy Black", BrandName: "Prusament",
				Class: "FFF", Type: "PLA", ColorRGBA: "#3D3E3DFF", Density: 1.24, MinPrint: 205, MaxPrint: 225,
				Tags: []string{"glitter"},
			},
		},
	}
}

func (f *fakeMaterials) Call(_ context.Context, p routesapi.CallParams) (routesapi.Response, error) {
	f.mu.Lock()
	defer f.mu.Unlock()

	key := p.Method + " " + p.Path
	f.calls = append(f.calls, key)

	if p.Module != materials.Namespace {
		return routesapi.Response{}, routesapi.ErrCallNotDeclared
	}

	if f.toolRule != nil && p.Method == "PUT" && strings.HasPrefix(p.Path, "/printers/mk1/tools/") {
		body, _ := json.Marshal(map[string]any{"status": 409, "code": "materials/TOOL_REFUSED",
			"title": "the material on this tool cannot be changed now", "params": f.toolRule})

		return routesapi.Response{Status: 409, Body: body}, nil
	}

	if status, ok := f.refuse[key]; ok {
		body, _ := json.Marshal(map[string]any{"status": status, "code": "materials/BUSY", "title": "The printer is printing"})

		return routesapi.Response{Status: status, Body: body}, nil
	}

	ok := func(v any) (routesapi.Response, error) {
		b, _ := json.Marshal(v)

		return routesapi.Response{Status: 200, Body: b}, nil
	}

	q := map[string]string{}

	for _, kv := range strings.Split(p.Query, "&") {
		if k, v, found := strings.Cut(kv, "="); found {
			q[k] = v
		}
	}

	switch {
	case key == "GET /spools":
		offset, _ := strconv.Atoi(q["offset"])
		limit, _ := strconv.Atoi(q["limit"])

		var page materials.SpoolPage

		for i, s := range f.spools {
			if i >= offset && len(page.Spools) < limit {
				page.Spools = append(page.Spools, s)
			}
		}

		page.Total = len(f.spools)
		if offset+limit < len(f.spools) {
			n := offset + limit
			page.Next = &n
		}

		return ok(page)
	case p.Method == "PATCH" && strings.HasPrefix(p.Path, "/spools/"):
		id, _ := strconv.ParseInt(strings.TrimPrefix(p.Path, "/spools/"), 10, 64)

		var patch materials.SpoolPatch
		_ = json.Unmarshal(p.Body, &patch)

		for i := range f.spools {
			if f.spools[i].ID == id {
				if patch.RemainingWeightG != nil {
					f.spools[i].RemainingWeightG = *patch.RemainingWeightG
				}

				return ok(f.spools[i])
			}
		}

		return routesapi.Response{Status: 404}, nil
	case key == "POST /spools":
		var d materials.SpoolDraft
		_ = json.Unmarshal(p.Body, &d)

		if d.FullWeightG > 0 && d.RemainingWeightG > d.FullWeightG-d.EmptyWeightG {
			body, _ := json.Marshal(map[string]any{"status": 422, "code": "materials/SPOOL_INVALID", "title": "remaining above net"})

			return routesapi.Response{Status: 422, Body: body}, nil
		}

		f.nextID++
		f.spools = append(f.spools, materials.Spool{
			ID: f.nextID, UUID: fmt.Sprintf("00000000-0000-4000-8000-%012d", f.nextID), MaterialUUID: d.MaterialUUID,
			MaterialName: "New", FullWeightG: d.FullWeightG, EmptyWeightG: d.EmptyWeightG, RemainingWeightG: d.RemainingWeightG,
		})

		return routesapi.Response{Status: 201, Body: []byte(fmt.Sprintf(`{"added":1,"ids":[%d]}`, f.nextID))}, nil
	case key == "GET /materials":
		return ok(materials.MaterialPage{Rows: []materials.Row{f.material.Row}, Total: 1})
	case strings.HasPrefix(key, "GET /materials/ffffffff"):
		body, _ := json.Marshal(map[string]any{"status": 404, "code": "materials/NOT_FOUND", "title": "no such material"})

		return routesapi.Response{Status: 404, Body: body}, nil
	case strings.HasPrefix(key, "GET /materials/"):
		return ok(f.material)
	case key == "GET /printers":
		return ok(map[string]any{"printers": []materials.Printer{{ID: "mk1", Name: "Printer A", State: "idle"}}})
	case key == "GET /printers/mk1/tools":
		ids := make([]string, 0, len(f.tools))
		for id := range f.tools {
			ids = append(ids, id)
		}

		sort.Strings(ids)

		pt := materials.PrinterTools{Printer: materials.Printer{ID: "mk1", Name: "Printer A"}}
		for _, id := range ids {
			pt.Tools = append(pt.Tools, *f.tools[id])
		}

		return ok(pt)
	case strings.HasPrefix(p.Path, "/printers/mk1/tools/"):
		tool := f.tools[strings.TrimPrefix(p.Path, "/printers/mk1/tools/")]
		if tool == nil {
			return routesapi.Response{Status: 404}, nil
		}

		if p.Method == "DELETE" {
			tool.Assignment = nil

			return routesapi.Response{Status: 204}, nil
		}

		var body struct {
			SpoolID int64 `json:"spool_id"`
		}
		_ = json.Unmarshal(p.Body, &body)

		id := body.SpoolID
		tool.Assignment = &materials.Assignment{SpoolID: &id}

		for i := range f.spools {
			if f.spools[i].ID == id {
				f.spools[i].Tool = &materials.ToolRef{DeviceID: "mk1", ToolID: tool.ID}
			}
		}

		return ok(tool.Assignment)
	}

	return routesapi.Response{Status: 404}, nil
}

// memStore is a Store in memory.
type memStore struct {
	mu sync.Mutex
	m  map[string][]byte
}

func (s *memStore) Get(_ context.Context, k string) ([]byte, error) {
	s.mu.Lock()
	defer s.mu.Unlock()

	v, ok := s.m[k]
	if !ok {
		return nil, ErrNoRecord
	}

	return v, nil
}

func (s *memStore) Put(_ context.Context, k string, v []byte) error {
	s.mu.Lock()
	defer s.mu.Unlock()

	s.m[k] = append([]byte(nil), v...)

	return nil
}

func (s *memStore) Delete(_ context.Context, k string) error {
	s.mu.Lock()
	defer s.mu.Unlock()

	delete(s.m, k)

	return nil
}

func (s *memStore) List(_ context.Context, prefix string) ([]string, error) {
	s.mu.Lock()
	defer s.mu.Unlock()

	var out []string

	for k := range s.m {
		if strings.HasPrefix(k, prefix) {
			out = append(out, k)
		}
	}

	sort.Strings(out)

	return out, nil
}

type rig struct {
	t     *testing.T
	fake  *fakeMaterials
	store *memStore
	svc   *Service
	h     http.Handler
	now   time.Time
}

func newRig(t *testing.T) *rig {
	t.Helper()

	r := &rig{t: t, fake: newFake(), store: &memStore{m: map[string][]byte{}}, now: time.Date(2026, 12, 13, 2, 0, 0, 0, time.UTC)}
	r.svc = New(materials.New(r.fake), r.store, func() time.Time { return r.now })
	r.h = r.svc.Handler()

	// The test station is paired with testKey, as after the page confirmed it.
	h := keyHash(testKey)
	pair, _ := json.Marshal(Pairing{KeyHash: hex.EncodeToString(h[:]), PairedAt: r.now, PairedBy: "user:test"})
	r.store.m["pair/"+st] = pair

	return r
}

// testKey is the key the test station st holds. rig.do adds it to every body
// that names st and carries no key of its own.
var testKey = strings.Repeat("a1", 32)

func (r *rig) do(method, path string, body any) (int, map[string]any) {
	r.t.Helper()

	var rd *bytes.Reader

	if m, ok := body.(map[string]any); ok && m["station"] == st {
		if _, has := m["key"]; !has {
			withKey := map[string]any{"key": testKey}
			for k, v := range m {
				withKey[k] = v
			}

			body = withKey
		}
	}

	if body != nil {
		b, _ := json.Marshal(body)
		rd = bytes.NewReader(b)
	} else {
		rd = bytes.NewReader(nil)
	}

	req := asPerson(r.t, httptest.NewRequest(method, path, rd))
	if body != nil {
		req.Header.Set("Content-Type", "application/json")
	}

	rec := httptest.NewRecorder()
	r.h.ServeHTTP(rec, req)

	out := map[string]any{}
	_ = json.Unmarshal(rec.Body.Bytes(), &out)

	return rec.Code, out
}

const st = "st_3f9a0c11d2e4"

var uid = "E004010812345678"

func blank() string { return base64.StdEncoding.EncodeToString(make([]byte, 320)) }

func TestRemaining(t *testing.T) {
	for _, c := range []struct{ gross, full, empty, want float64 }{
		{1012.4, 1193, 193, 819.4},
		{150, 1193, 193, 0},     // below the empty spool
		{1400, 1193, 193, 1000}, // above full: capped at the net capacity
		{1400, 0, 193, 1207},    // full unknown: no cap
	} {
		if got := Remaining(c.gross, c.full, c.empty); got != c.want {
			t.Errorf("Remaining(%v, %v, %v) = %v, want %v", c.gross, c.full, c.empty, got, c.want)
		}
	}
}

func TestHelloRemembersTheStation(t *testing.T) {
	r := newRig(t)

	code, out := r.do("POST", "/device/v1/hello", map[string]any{"station": st, "firmware": "0.1.0", "lang": "de-DE"})
	if code != 200 || out["lang"] != "de" || out["name"] != "Spool station d2e4" {
		t.Fatalf("hello %d %v", code, out)
	}

	if len(out["empty_weights"].([]any)) == 0 {
		t.Error("no empty weight presets")
	}

	if code, _ := r.do("POST", "/device/v1/hello", map[string]any{"station": "nope"}); code != 400 {
		t.Errorf("bad station id: %d", code)
	}

	_, list := r.do("GET", "/stations", nil)
	if n := len(list["stations"].([]any)); n != 1 {
		t.Errorf("%d stations listed", n)
	}
}

func TestWeighBooksNetWeight(t *testing.T) {
	r := newRig(t)

	code, out := r.do("POST", "/device/v1/spools/7/weigh", map[string]any{"station": st, "gross_g": 1012.4})
	if code != 200 || out["booked_g"] != 819.4 {
		t.Fatalf("weigh %d %v", code, out)
	}

	if got := r.fake.spools[0].RemainingWeightG; got != 819.4 {
		t.Errorf("Materials holds %v", got)
	}
}

func TestWeighAsksForAnUnknownEmptyWeightAndRemembersIt(t *testing.T) {
	r := newRig(t)

	code, out := r.do("POST", "/device/v1/spools/8/weigh", map[string]any{"station": st, "gross_g": 700})
	if code != 409 || out["code"] != CodeEmptyWeightUnknown {
		t.Fatalf("without empty weight: %d %v", code, out)
	}

	code, out = r.do("POST", "/device/v1/spools/8/weigh", map[string]any{"station": st, "gross_g": 700, "empty_g": 230})
	if code != 200 || out["booked_g"] != 470.0 {
		t.Fatalf("with empty weight: %d %v", code, out)
	}

	// The next weighing needs no empty weight any more.
	code, out = r.do("POST", "/device/v1/spools/8/weigh", map[string]any{"station": st, "gross_g": 600})
	if code != 200 || out["booked_g"] != 370.0 {
		t.Fatalf("remembered: %d %v", code, out)
	}
}

func TestGetOneSpool(t *testing.T) {
	r := newRig(t)

	code, out := r.do("GET", "/device/v1/spools/7", nil)
	if code != 200 || out["spool"].(map[string]any)["material"] != "PLA Prusa Galaxy Black" {
		t.Fatalf("get %d %v", code, out)
	}

	if code, out := r.do("GET", "/device/v1/spools/999", nil); code != 404 || out["code"] != CodeUnknownSpool {
		t.Errorf("missing %d %v", code, out)
	}
}

func TestCreateSpoolFromTheScale(t *testing.T) {
	r := newRig(t)

	code, out := r.do("POST", "/device/v1/spools", map[string]any{
		"station": st, "material": "1aaca54a-431f-5601-adf5-85dd018f487f", "gross_g": 1180, "empty_g": 193,
	})
	if code != 201 {
		t.Fatalf("create %d %v", code, out)
	}

	sp := out["spool"].(map[string]any)
	if sp["remaining_g"] != 987.0 || sp["full_g"] != 1180.0 {
		t.Errorf("spool %v", sp)
	}
}

func TestAssignAndRefusalIsPassedOn(t *testing.T) {
	r := newRig(t)

	code, out := r.do("POST", "/device/v1/spools/7/assign", map[string]any{"printer": "mk1", "tool": "slot-2"})
	if code != 200 || out["spool"].(map[string]any)["tool"] == nil {
		t.Fatalf("assign %d %v", code, out)
	}

	_, printers := r.do("GET", "/device/v1/printers", nil)
	tools := printers["printers"].([]any)[0].(map[string]any)["tools"].([]any)

	if len(tools) != 2 {
		t.Errorf("a printer with slots offers only its slots, got %v", tools)
	}

	if tools[1].(map[string]any)["label"] != "Slot 2" || tools[1].(map[string]any)["spool_id"] != 7.0 {
		t.Errorf("slot 2 %v", tools[1])
	}

	r.fake.refuse["PUT /printers/mk1/tools/slot-1"] = 409

	code, out = r.do("POST", "/device/v1/spools/7/assign", map[string]any{"printer": "mk1", "tool": "slot-1"})
	if code != 502 || out["code"] != CodeMaterialsRefused || out["detail"] != "The printer is printing" {
		t.Errorf("refusal %d %v", code, out)
	}
}

func TestToolRefusalsGetTheirOwnCodes(t *testing.T) {
	r := newRig(t)
	r.fake.tools["slot-1"].Reported = &materials.Reported{Abbreviation: "PLA", Type: "PLA"}

	cases := []struct {
		rule   map[string]any
		code   string
		detail string
	}{
		{map[string]any{"reason": "reported-loaded", "state": "IDLE"}, CodeToolLoaded, "PLA"},
		{map[string]any{"reason": "printing", "state": "PRINTING"}, CodeToolPrinting, ""},
		{map[string]any{"reason": "busy", "state": "ATTENTION"}, CodeToolBusy, "ATTENTION"},
		{map[string]any{"reason": "reported-empty", "state": "IDLE"}, CodeToolEmpty, ""},
		{map[string]any{"reason": "nfc", "state": "IDLE"}, CodeToolFromNFC, ""},
		{map[string]any{"reason": "something-new"}, CodeMaterialsRefused, "the material on this tool cannot be changed now"},
	}

	for _, c := range cases {
		r.fake.toolRule = c.rule

		code, out := r.do("POST", "/device/v1/spools/8/assign", map[string]any{"printer": "mk1", "tool": "slot-1"})
		if out["code"] != c.code || (out["detail"] != nil && out["detail"] != c.detail) || (out["detail"] == nil && c.detail != "") {
			t.Errorf("%v: %d %v", c.rule, code, out)
		}
	}
}

func TestWriteReadAndLinkATag(t *testing.T) {
	r := newRig(t)

	code, read := r.do("POST", "/device/v1/tags/read", map[string]any{"station": st, "uid": uid, "memory": blank()})
	if code != 200 || read["format"] != "blank" || read["spool"] != nil {
		t.Fatalf("blank read %d %v", code, read)
	}

	code, pl := r.do("POST", "/device/v1/tags/plan", map[string]any{"station": st, "uid": uid, "spool": 7, "memory": blank()})
	if code != 200 {
		t.Fatalf("plan %d %v", code, pl)
	}

	image, _ := base64.StdEncoding.DecodeString(pl["image"].(string))
	if len(image) != 320 || pl["blocks"] != 80.0 {
		t.Fatalf("image %d bytes, %v blocks", len(image), pl["blocks"])
	}

	p, err := opt.Parse(image)
	if err != nil || p.Format != opt.FormatOpenPrintTag {
		t.Fatalf("planned image does not parse: %v %v", p.Format, err)
	}

	m := opt.DecodeMain(p.Main, nil)
	if m.InstanceUUID.String() != "3b0b6a52-6f3c-4c55-9c2e-61a8d1e3f7aa" || m.Name != "PLA Prusa Galaxy Black" ||
		m.EmptyContainerG != 193 || m.ActualNetWeightG != 1000 || m.MaxPrintTemp != 225 || m.FilamentDiameterMM != 1.75 {
		t.Errorf("tag says %+v", m)
	}

	// A read-back with one wrong byte is refused and links nothing.
	bad := append([]byte(nil), image...)
	bad[100] ^= 0xff

	code, out := r.do("POST", "/device/v1/tags/confirm", map[string]any{
		"station": st, "uid": uid, "token": pl["token"], "memory": base64.StdEncoding.EncodeToString(bad),
	})
	if code != 409 || out["code"] != CodeTagVerifyFailed || out["params"].(map[string]any)["block"] != 25.0 {
		t.Fatalf("bad read-back %d %v", code, out)
	}

	// The plan is used up by the failed confirm; plan again and confirm.
	_, pl = r.do("POST", "/device/v1/tags/plan", map[string]any{"station": st, "uid": uid, "spool": 7, "memory": blank()})

	code, out = r.do("POST", "/device/v1/tags/confirm", map[string]any{
		"station": st, "uid": uid, "token": pl["token"], "memory": pl["image"],
	})
	if code != 200 || out["match"] != "link" || out["spool"].(map[string]any)["id"] != 7.0 {
		t.Fatalf("confirm %d %v", code, out)
	}

	// Reading the written tag finds the spool by the link.
	code, out = r.do("POST", "/device/v1/tags/read", map[string]any{"station": st, "uid": uid, "memory": pl["image"]})
	if code != 200 || out["format"] != "openprinttag" || out["match"] != "link" {
		t.Fatalf("read back %d %v", code, out)
	}

	// Without the link (another installation), the instance_uuid still finds it.
	_ = r.store.Delete(context.Background(), "tag/"+uid)

	_, out = r.do("POST", "/device/v1/tags/read", map[string]any{"station": st, "uid": uid, "memory": pl["image"]})
	if out["match"] != "instance" || out["spool"].(map[string]any)["id"] != 7.0 {
		t.Errorf("by instance %v", out)
	}
}

func TestPlanExpiresAndIsBoundToTheTag(t *testing.T) {
	r := newRig(t)

	_, pl := r.do("POST", "/device/v1/tags/plan", map[string]any{"station": st, "uid": uid, "spool": 7, "memory": blank()})

	code, out := r.do("POST", "/device/v1/tags/confirm", map[string]any{
		"station": st, "uid": "E0040108AAAAAAAA", "token": pl["token"], "memory": pl["image"],
	})
	if code != 409 || out["code"] != CodePlanExpired {
		t.Errorf("other tag %d %v", code, out)
	}

	_, pl = r.do("POST", "/device/v1/tags/plan", map[string]any{"station": st, "uid": uid, "spool": 7, "memory": blank()})
	r.now = r.now.Add(11 * time.Minute)

	if code, out := r.do("POST", "/device/v1/tags/confirm", map[string]any{
		"station": st, "uid": uid, "token": pl["token"], "memory": pl["image"],
	}); code != 409 || out["code"] != CodePlanExpired {
		t.Errorf("expired %d %v", code, out)
	}
}

func TestSelectionFromThePageReachesTheStationOnce(t *testing.T) {
	r := newRig(t)

	r.do("POST", "/device/v1/hello", map[string]any{"station": st})

	if code, _ := r.do("POST", "/stations/"+st+"/select", map[string]any{"kind": "spool", "spool_id": 7}); code != 202 {
		t.Fatalf("select %d", code)
	}

	_, s1 := r.do("POST", "/device/v1/state", map[string]any{"station": st, "gross_g": 1000.04, "stable": true,
		"tag": map[string]any{"uid": strings.ToLower(uid)}})
	if s1["selection"] == nil || s1["selection"].(map[string]any)["spool_id"] != 7.0 {
		t.Fatalf("first state %v", s1)
	}

	_, s2 := r.do("POST", "/device/v1/state", map[string]any{"station": st, "gross_g": 1000})
	if s2["selection"] != nil {
		t.Errorf("selection delivered twice: %v", s2)
	}

	_, list := r.do("GET", "/stations", nil)
	live := list["stations"].([]any)[0].(map[string]any)["live"].(map[string]any)

	if live["online"] != true || live["gross_g"] != 1000.0 {
		t.Errorf("live %v", live)
	}

	if code, _ := r.do("POST", "/stations/st_000000000000/select", map[string]any{"kind": "spool", "spool_id": 7}); code != 404 {
		t.Errorf("unknown station: %d", code)
	}
}

func TestMaterialsMissingIsReported(t *testing.T) {
	r := newRig(t)
	r.svc = New(materials.New(missing{}), r.store, nil)
	r.h = r.svc.Handler()

	code, out := r.do("GET", "/device/v1/materials?q=pla", nil)
	if code != 503 || out["code"] != CodeMaterialsUnavailble {
		t.Errorf("%d %v", code, out)
	}
}

type missing struct{}

func (missing) Call(context.Context, routesapi.CallParams) (routesapi.Response, error) {
	return routesapi.Response{}, routesapi.ErrCallUnavailable
}

// asPerson gives a request the principal the host would pass.
func asPerson(t *testing.T, req *http.Request) *http.Request {
	t.Helper()

	inner, err := routesapi.Request{Method: http.MethodGet, Path: "/", Principal: "user:test"}.HTTP(req.Context())
	if err != nil {
		t.Fatal(err)
	}

	return req.WithContext(inner.Context())
}

func TestAStationSavesEmptyWeightsForAll(t *testing.T) {
	r := newRig(t)

	code, out := r.do("POST", "/device/v1/empty-weights", map[string]any{"station": st, "label": " eSun 1 kg ", "grams": 224.04})
	if code != 200 {
		t.Fatalf("save %d %v", code, out)
	}

	weights := out["empty_weights"].([]any)
	last := weights[len(weights)-1].(map[string]any)

	if len(weights) != 4 || last["label"] != "eSun 1 kg" || last["grams"] != 224.0 {
		t.Fatalf("after saving %v", weights)
	}

	// The same name again replaces it, also over a preset of that name.
	r.do("POST", "/device/v1/empty-weights", map[string]any{"station": st, "label": "ESUN 1 kg", "grams": 230})
	r.do("POST", "/device/v1/empty-weights", map[string]any{"station": st, "label": "Plastic 1 kg", "grams": 245})

	_, hello := r.do("POST", "/device/v1/hello", map[string]any{"station": st, "firmware": "test"})
	got := map[string]float64{}

	for _, w := range hello["empty_weights"].([]any) {
		m := w.(map[string]any)
		got[m["label"].(string)] = m["grams"].(float64)
	}

	if len(got) != 4 || got["ESUN 1 kg"] != 230 || got["Plastic 1 kg"] != 245 || got["Prusament (cardboard)"] != 193 {
		t.Fatalf("hello offers %v", got)
	}

	// The page lists and deletes them.
	_, page := r.do("GET", "/empty-weights", nil)
	saved := page["saved"].([]any)

	if len(saved) != 2 || len(page["presets"].([]any)) != 3 {
		t.Fatalf("page %v", page)
	}

	id := saved[0].(map[string]any)["id"].(string)
	if code, _ := r.do("DELETE", "/empty-weights/"+id, nil); code != 204 {
		t.Fatalf("delete %d", code)
	}

	if code, out := r.do("DELETE", "/empty-weights/"+id, nil); code != 404 || out["code"] != CodeUnknownEmpty {
		t.Errorf("delete again %d %v", code, out)
	}
}

func TestSavingAnEmptyWeightIsChecked(t *testing.T) {
	r := newRig(t)

	for _, body := range []map[string]any{
		{"station": st, "label": "", "grams": 200},
		{"station": st, "label": strings.Repeat("x", 33), "grams": 200},
		{"station": st, "label": "bad\nname", "grams": 200},
		{"station": st, "label": "tiny", "grams": 2},
		{"station": st, "label": "huge", "grams": 5000},
	} {
		if code, out := r.do("POST", "/device/v1/empty-weights", body); code != 400 {
			t.Errorf("%v: %d %v", body, code, out)
		}
	}

	// Only a paired station with its key.
	code, out := r.do("POST", "/device/v1/empty-weights", map[string]any{"station": st, "key": strings.Repeat("b2", 32), "label": "x", "grams": 200})
	if code != 403 || out["code"] != CodeKeyRefused {
		t.Errorf("wrong key %d %v", code, out)
	}

	for i := 0; i < maxSaved; i++ {
		r.do("POST", "/device/v1/empty-weights", map[string]any{"station": st, "label": fmt.Sprintf("spool %d", i), "grams": 200})
	}

	if code, out := r.do("POST", "/device/v1/empty-weights", map[string]any{"station": st, "label": "one more", "grams": 200}); code != 409 || out["code"] != CodeTooManyEmpty {
		t.Errorf("past the limit %d %v", code, out)
	}
}
