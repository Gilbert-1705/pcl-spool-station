package station

import (
	"context"
	"errors"
	"math"
	"net/http"
	"strconv"
	"strings"
	"time"
	"unicode/utf8"

	"github.com/prusa3d/prusa-connect/sdk/routesapi"

	"github.com/gilbert-1705/pcl-spool-station/internal/materials"
)

// SpoolView is a spool as the station shows it.
type SpoolView struct {
	ID         int64      `json:"id"`
	UUID       string     `json:"uuid"`
	Material   string     `json:"material"`
	MaterialID string     `json:"material_uuid"`
	Brand      string     `json:"brand"`
	Type       string     `json:"type"`
	Color      string     `json:"color"`
	RemainingG float64    `json:"remaining_g"`
	FullG      float64    `json:"full_g,omitempty"`
	EmptyG     float64    `json:"empty_g,omitempty"`
	Location   string     `json:"location,omitempty"`
	Tagged     bool       `json:"tagged"`
	Tool       *ToolPlace `json:"tool,omitempty"`
}

// ToolPlace says where a spool is loaded.
type ToolPlace struct {
	Printer string `json:"printer"`
	Tool    string `json:"tool"`
}

func viewOf(s materials.Spool, tagged bool) SpoolView {
	v := SpoolView{
		ID: s.ID, UUID: s.UUID, Material: s.MaterialName, MaterialID: s.MaterialUUID, Brand: s.BrandName,
		Type: s.Type, Color: s.ColorRGBA, RemainingG: round1(s.RemainingWeightG), FullG: s.FullWeightG,
		EmptyG: s.EmptyWeightG, Location: s.Location, Tagged: tagged,
	}

	if s.Tool != nil && !s.Tool.Gone {
		v.Tool = &ToolPlace{Printer: s.Tool.DeviceID, Tool: s.Tool.ToolID}
	}

	return v
}

func round1(v float64) float64 { return math.Round(v*10) / 10 }

// Remaining computes the filament left on a spool from its gross weight.
// full and empty are Materials' gross full weight and empty spool weight. A
// full weight of zero means "not known": only the lower bound applies.
func Remaining(gross, full, empty float64) float64 {
	net := gross - empty
	if net < 0 {
		net = 0
	}

	if limit := full - empty; full > 0 && limit > 0 && net > limit {
		net = limit
	}

	return round1(net)
}

type helloIn struct {
	Station  string `json:"station"`
	Key      string `json:"key"`
	Firmware string `json:"firmware"`
	Lang     string `json:"lang"`
	Skin     string `json:"skin"`
	// PrefsChanged: a person chose the language or skin on the station while
	// it was offline, so the station's choice wins over the stored one.
	PrefsChanged bool `json:"prefs_changed"`
	// PairCode is the code the station shows while it is not paired.
	PairCode string `json:"pair_code"`
}

type helloOut struct {
	Station string `json:"station"`
	Name    string `json:"name"`
	Prefs
	EmptyWeights []EmptyWeight `json:"empty_weights"`
	ServerTime   time.Time     `json:"server_time"`
}

func (s *Service) hello(w http.ResponseWriter, r *http.Request) {
	var in helloIn
	if !decode(w, r, &in) {
		return
	}

	if !validStation(in.Station) || !stationKey.MatchString(in.Key) {
		badRequest(w, "station must be st_ and 12 hex digits, key 64 lower-case hex digits")

		return
	}

	// A paired station must show its key. One that is not paired yet asks to
	// be, with the code on its screen; nothing else is answered until a
	// person enters that code on the page.
	p, paired, err := s.pairing(r.Context(), in.Station)
	if err != nil {
		// Not "not paired": the station would throw its key away.
		pairingFailed(w)

		return
	}

	if paired {
		if !keyMatches(p, in.Key) {
			problem(w, http.StatusForbidden, CodeKeyRefused, "The station key is not the paired one",
				"Unpair the station on the page and pair it again.", nil)

			return
		}
	} else {
		if !pairCode.MatchString(in.PairCode) {
			badRequest(w, "pair_code must be 6 digits while the station is not paired")

			return
		}

		room, err := s.roomForUnpaired(r.Context(), in.Station)
		if err != nil {
			storeFailed(w, "The stations could not be read")

			return
		}

		if !room {
			problem(w, http.StatusTooManyRequests, CodeTooManyStations, "Too many stations wait to be paired",
				"Pair a waiting station on the page first.", nil)

			return
		}

		fresh := s.offerPairing(in.Station, in.Key, in.PairCode)
		s.noteStation(r.Context(), in.Station, in.Firmware)
		problem(w, http.StatusForbidden, CodePairingRequired, "The station is not paired",
			"Enter the code the station shows on the page.", map[string]any{"new_code": !fresh})

		return
	}

	now := s.now().UTC()

	rec, err := s.record(r.Context(), in.Station)
	if unread(err) {
		// Storing a new record would lose the station's name and look.
		storeFailed(w, "The station could not be read")

		return
	}

	fresh := err != nil

	if fresh {
		rec = Record{ID: in.Station, Name: "Spool station " + in.Station[len(in.Station)-4:], FirstSeen: now}
	}

	firmware := in.Firmware
	if len(firmware) > 40 || !utf8.ValidString(firmware) {
		firmware = "?"
	}

	rec.Firmware, rec.LastSeen = firmware, now

	// The station's own choice counts for a new station, one that had none
	// yet, and one changed on the station while offline. Unknown ones are
	// ignored.
	if code, ok := s.pickLanguage(r.Context(), in.Lang); ok && (fresh || in.PrefsChanged || rec.Lang == "") {
		rec.Lang = code
	}

	if (fresh || in.PrefsChanged || rec.Skin == "") && s.knownSkin(r.Context(), in.Skin) {
		rec.Skin = in.Skin
	}

	if err := s.putJSON(r.Context(), "station/"+in.Station, rec); err != nil {
		storeFailed(w, "The station could not be stored")

		return
	}

	s.mu.Lock()
	l := s.liveOf(in.Station)
	l.Firmware, l.SeenAt = in.Firmware, now
	s.mu.Unlock()

	weights := s.emptyWeights(r.Context())

	answer(w, http.StatusOK, helloOut{
		Station: rec.ID, Name: rec.Name, Prefs: s.prefsOf(r.Context(), rec), EmptyWeights: weights, ServerTime: now,
	})
}

// noteStation keeps a record of a station that asks to be paired, so the
// page lists it. Its prefs are left alone until it is paired.
func (s *Service) noteStation(ctx context.Context, id, firmware string) {
	now := s.now().UTC()

	rec, err := s.record(ctx, id)
	if unread(err) {
		return
	}

	if err != nil {
		rec = Record{ID: id, Name: "Spool station " + id[len(id)-4:], FirstSeen: now}
	}

	if len(firmware) > 40 || !utf8.ValidString(firmware) {
		firmware = "?"
	}

	rec.Firmware, rec.LastSeen = firmware, now
	_ = s.putJSON(ctx, "station/"+id, rec)
}

// liveOf returns the live entry of a station, made on first use. Hold s.mu.
func (s *Service) liveOf(id string) *Live {
	l, ok := s.live[id]
	if !ok {
		l = &Live{Station: id}
		s.live[id] = l
	}

	return l
}

type stateIn struct {
	Station string  `json:"station"`
	Key     string  `json:"key"`
	GrossG  float64 `json:"gross_g"`
	Stable  bool    `json:"stable"`
	Tag     *struct {
		UID string `json:"uid"`
	} `json:"tag"`
	Screen  string `json:"screen"`
	SpoolID int64  `json:"spool_id"`
}

func (s *Service) state(w http.ResponseWriter, r *http.Request) {
	var in stateIn
	if !decode(w, r, &in) {
		return
	}

	if !within(in.GrossG, -maxReadingG, maxReadingG) || in.SpoolID < 0 {
		badRequest(w, "gross_g must be -1000000 to 1000000, spool_id 0 or more")

		return
	}

	// The live weight is only shown. An overloaded or unplugged load cell can
	// read far out; the station must not go offline for it, so the weight is
	// held to what a scale can show instead of refused.
	in.GrossG = math.Max(minStateG, math.Min(maxGrossG, in.GrossG))

	if !s.authStation(w, r, in.Station, in.Key) {
		return
	}

	s.mu.Lock()
	l := s.liveOf(in.Station)
	l.GrossG, l.Stable, l.Screen, l.SpoolID, l.SeenAt = round1(in.GrossG), in.Stable, in.Screen, in.SpoolID, s.now().UTC()
	l.TagUID = ""

	if in.Tag != nil {
		l.TagUID = normalUID(in.Tag.UID)
	}

	sel, has := s.selection[in.Station]
	delete(s.selection, in.Station)
	s.mu.Unlock()

	out := map[string]any{"selection": nil}
	if has {
		out["selection"] = sel
	}

	// The prefs, so a change on the page reaches the station within seconds.
	if rec, err := s.record(r.Context(), in.Station); err == nil {
		out["prefs"] = s.prefsOf(r.Context(), rec)
		// A firmware update offered on the page, unless it runs already.
		if offer := s.offerFor(r.Context(), in.Station, rec.Firmware); offer != nil {
			out["firmware"] = offer
		}
	}

	answer(w, http.StatusOK, out)
}

func intQuery(r *http.Request, key string, fallback, lo, hi int) int {
	v, err := strconv.Atoi(r.URL.Query().Get(key))
	if err != nil {
		return fallback
	}

	return min(max(v, lo), hi)
}

type materialRow struct {
	UUID   string `json:"uuid"`
	Name   string `json:"name"`
	Brand  string `json:"brand"`
	Type   string `json:"type"`
	Color  string `json:"color"`
	Spools int    `json:"spools"`
}

func (s *Service) listMaterials(w http.ResponseWriter, r *http.Request) {
	q := r.URL.Query()

	page, err := s.materials.Materials(r.Context(), routesapi.PrincipalOf(r), materials.MaterialQuery{
		Q:       strings.TrimSpace(q.Get("q")),
		InStock: q.Get("in_stock") == "true",
		Offset:  intQuery(r, "offset", 0, 0, 1<<20),
		Limit:   intQuery(r, "limit", 20, 1, 50),
	})
	if err != nil {
		fromMaterials(w, err)

		return
	}

	rows := make([]materialRow, 0, len(page.Rows))
	for _, m := range page.Rows {
		rows = append(rows, materialRow{UUID: m.UUID, Name: m.Name, Brand: m.BrandName, Type: m.Type, Color: m.ColorRGBA, Spools: m.Spools})
	}

	answer(w, http.StatusOK, map[string]any{"rows": rows, "next": page.Next, "total": page.Total})
}

func (s *Service) taggedSpools(r *http.Request) map[int64]bool {
	tagged := map[int64]bool{}

	keys, err := s.store.List(r.Context(), "tag/")
	if err != nil {
		return tagged
	}

	for _, k := range keys {
		if l, ok := s.link(r.Context(), strings.TrimPrefix(k, "tag/")); ok {
			tagged[l.SpoolID] = true
		}
	}

	return tagged
}

func (s *Service) listSpools(w http.ResponseWriter, r *http.Request) {
	page, err := s.materials.Spools(r.Context(), routesapi.PrincipalOf(r), r.URL.Query().Get("material"),
		intQuery(r, "offset", 0, 0, 1<<20), intQuery(r, "limit", 20, 1, 50))
	if err != nil {
		fromMaterials(w, err)

		return
	}

	tagged := s.taggedSpools(r)
	rows := make([]SpoolView, 0, len(page.Spools))

	for _, sp := range page.Spools {
		if sp.ArchivedAt != nil {
			continue
		}

		rows = append(rows, viewOf(sp, tagged[sp.ID]))
	}

	answer(w, http.StatusOK, map[string]any{"rows": rows, "next": page.Next, "total": page.Total})
}

type toolOut struct {
	ID      string `json:"id"`
	Label   string `json:"label"`
	Kind    string `json:"kind"`
	SpoolID *int64 `json:"spool_id"`
	Color   string `json:"color,omitempty"`
}

type printerOut struct {
	ID    string    `json:"id"`
	Name  string    `json:"name"`
	State string    `json:"state"`
	Tools []toolOut `json:"tools"`
}

// toolLabel turns a Materials tool id into what the screen shows: the kind,
// capitalised, and the number Materials gives the tool ("slot-2" is "Slot 2").
func toolLabel(t materials.Tool) string {
	id := t.ID
	if i := strings.LastIndexAny(id, "-_"); i >= 0 {
		id = id[i+1:]
	}

	kind := "Tool"

	switch t.Kind {
	case "slot":
		kind = "Slot"
	case "head":
		kind = "Head"
	}

	return kind + " " + id
}

func (s *Service) listPrinters(w http.ResponseWriter, r *http.Request) {
	principal := routesapi.PrincipalOf(r)

	printers, err := s.materials.Printers(r.Context(), principal)
	if err != nil {
		fromMaterials(w, err)

		return
	}

	out := make([]printerOut, 0, len(printers))

	for _, p := range printers {
		pt, err := s.materials.Tools(r.Context(), principal, p.ID)
		if err != nil {
			fromMaterials(w, err)

			return
		}

		// A printer with a multi-material unit offers its slots; one without
		// offers its heads.
		hasSlots := false

		for _, t := range pt.Tools {
			if t.Kind == "slot" {
				hasSlots = true
			}
		}

		po := printerOut{ID: p.ID, Name: p.Name, State: p.State, Tools: []toolOut{}}

		for _, t := range pt.Tools {
			if hasSlots && t.Kind != "slot" {
				continue
			}

			to := toolOut{ID: t.ID, Label: toolLabel(t), Kind: t.Kind}
			if t.Assignment != nil {
				to.SpoolID, to.Color = t.Assignment.SpoolID, t.Assignment.ColorRGBA
			}

			po.Tools = append(po.Tools, to)
		}

		out = append(out, po)
	}

	answer(w, http.StatusOK, map[string]any{"printers": out})
}

func pathID(w http.ResponseWriter, r *http.Request) (int64, bool) {
	id, err := strconv.ParseInt(r.PathValue("id"), 10, 64)
	if err != nil || id <= 0 {
		badRequest(w, "the spool id is not a positive number")

		return 0, false
	}

	return id, true
}

func (s *Service) spoolByID(r *http.Request, id int64) (materials.Spool, error) {
	return s.materials.FindSpool(r.Context(), routesapi.PrincipalOf(r), func(sp materials.Spool) bool { return sp.ID == id })
}

type weighIn struct {
	Station string   `json:"station"`
	Key     string   `json:"key"`
	GrossG  float64  `json:"gross_g"`
	EmptyG  *float64 `json:"empty_g"`
}

func (s *Service) weigh(w http.ResponseWriter, r *http.Request) {
	id, ok := pathID(w, r)
	if !ok {
		return
	}

	var in weighIn
	if !decode(w, r, &in) {
		return
	}

	if !s.authStation(w, r, in.Station, in.Key) {
		return
	}

	if !within(in.GrossG, 0, maxGrossG) {
		badRequest(w, "gross_g out of range")

		return
	}

	sp, err := s.spoolByID(r, id)
	if err != nil {
		fromMaterials(w, err)

		return
	}

	empty := sp.EmptyWeightG
	if empty <= 0 {
		empty = s.knownEmpty(r, id)
	}

	if in.EmptyG != nil && *in.EmptyG > 0 && *in.EmptyG < 2000 {
		empty = *in.EmptyG
		s.rememberEmpty(r, id, empty)
	}

	if empty <= 0 {
		problem(w, http.StatusConflict, CodeEmptyWeightUnknown, "The empty weight of this spool is not known",
			"Send empty_g with the weight of the empty spool.", map[string]any{"spool_id": id})

		return
	}

	// Materials takes no empty weight through PATCH, so one the station
	// supplied is kept by this module under empty/<id>. The full weight bounds
	// the result only when Materials knows it.
	remaining := Remaining(in.GrossG, sp.FullWeightG, empty)

	updated, err := s.materials.PatchSpool(r.Context(), routesapi.PrincipalOf(r), id, materials.SpoolPatch{RemainingWeightG: &remaining})
	if err != nil {
		fromMaterials(w, err)

		return
	}

	_, tagged := s.linkOfSpool(r, id)
	answer(w, http.StatusOK, map[string]any{"spool": viewOf(updated, tagged), "booked_g": remaining})
}

// linkOfSpool finds the tag of a spool, if one is linked.
func (s *Service) linkOfSpool(r *http.Request, id int64) (Link, bool) {
	keys, err := s.store.List(r.Context(), "tag/")
	if err != nil {
		return Link{}, false
	}

	for _, k := range keys {
		if l, ok := s.link(r.Context(), strings.TrimPrefix(k, "tag/")); ok && l.SpoolID == id {
			return l, true
		}
	}

	return Link{}, false
}

type createIn struct {
	Station  string  `json:"station"`
	Key      string  `json:"key"`
	Material string  `json:"material"`
	GrossG   float64 `json:"gross_g"`
	EmptyG   float64 `json:"empty_g"`
	FullG    float64 `json:"full_g"`
	Location int64   `json:"location"`
}

func (s *Service) createSpool(w http.ResponseWriter, r *http.Request) {
	var in createIn
	if !decode(w, r, &in) {
		return
	}

	if !s.authStation(w, r, in.Station, in.Key) {
		return
	}

	if in.Material == "" || in.EmptyG <= 0 || in.GrossG <= in.EmptyG || in.GrossG > maxGrossG {
		badRequest(w, "material, empty_g and a gross_g above empty_g are required")

		return
	}

	if in.EmptyG > maxEmptyG || !within(in.FullG, 0, maxGrossG) || in.Location < 0 || in.Location > maxLocation {
		badRequest(w, "empty_g must be at most 2000, full_g 0 to 20000, location 0 to 2147483647")

		return
	}

	full := in.FullG
	if full < in.GrossG {
		full = in.GrossG
	}

	principal := routesapi.PrincipalOf(r)
	remaining := Remaining(in.GrossG, full, in.EmptyG)

	ids, err := s.materials.AddSpools(r.Context(), principal, materials.SpoolDraft{
		MaterialUUID: in.Material, FullWeightG: round1(full), EmptyWeightG: round1(in.EmptyG),
		RemainingWeightG: remaining, Quantity: 1, LocationID: in.Location,
		Notes: "Added at spool station " + in.Station,
	})
	if err != nil {
		fromMaterials(w, err)

		return
	}

	if len(ids) == 0 {
		fromMaterials(w, errors.New("materials added no spool"))

		return
	}

	sp, err := s.spoolByID(r, ids[0])
	if err != nil {
		fromMaterials(w, err)

		return
	}

	answer(w, http.StatusCreated, map[string]any{"spool": viewOf(sp, false)})
}

type assignIn struct {
	Printer string `json:"printer"`
	Tool    string `json:"tool"`
}

func (s *Service) assign(w http.ResponseWriter, r *http.Request) {
	s.assignOrNot(w, r, true)
}

func (s *Service) unassign(w http.ResponseWriter, r *http.Request) {
	s.assignOrNot(w, r, false)
}

func (s *Service) assignOrNot(w http.ResponseWriter, r *http.Request, put bool) {
	id, ok := pathID(w, r)
	if !ok {
		return
	}

	var in assignIn
	if !decode(w, r, &in) {
		return
	}

	if in.Printer == "" || in.Tool == "" {
		badRequest(w, "printer and tool are required")

		return
	}

	principal := routesapi.PrincipalOf(r)

	var err error
	if put {
		err = s.materials.Assign(r.Context(), principal, in.Printer, in.Tool, id)
	} else {
		err = s.materials.Unassign(r.Context(), principal, in.Printer, in.Tool)
	}

	if err != nil {
		s.toolRefused(w, r, err, principal, in)

		return
	}

	sp, err := s.spoolByID(r, id)
	if err != nil {
		fromMaterials(w, err)

		return
	}

	_, tagged := s.linkOfSpool(r, id)
	answer(w, http.StatusOK, map[string]any{"spool": viewOf(sp, tagged)})
}

// toolRefused answers a failed assign or unassign. A refusal by the tool
// rules gets a code of its own, so the station can say what to do: for a
// different material loaded, which one, read from the printer's tools.
func (s *Service) toolRefused(w http.ResponseWriter, r *http.Request, err error, principal string, in assignIn) {
	var refusal *materials.Refusal
	if !errors.As(err, &refusal) || refusal.Code != materials.ToolRefused {
		fromMaterials(w, err)

		return
	}

	reason := refusal.Param("reason")

	known, ok := toolCodes[reason]
	if !ok {
		fromMaterials(w, err)

		return
	}

	detail := ""

	switch reason {
	case "busy":
		detail = refusal.Param("state")
	case "reported-loaded":
		detail = s.reportedOn(r, principal, in)
	}

	problem(w, http.StatusConflict, known.code, known.title, detail,
		map[string]any{"reason": reason, "state": refusal.Param("state")})
}

// reportedOn is the material the printer reports on a tool, "" when it
// cannot be read.
func (s *Service) reportedOn(r *http.Request, principal string, in assignIn) string {
	pt, err := s.materials.Tools(r.Context(), principal, in.Printer)
	if err != nil {
		return ""
	}

	for _, t := range pt.Tools {
		if t.ID != in.Tool || t.Reported == nil {
			continue
		}

		name := t.Reported.Abbreviation
		if name == "" {
			name = t.Reported.Type
		}

		// A person can name the filament on the printer: keep it short.
		if len([]rune(name)) > 24 {
			name = string([]rune(name)[:24])
		}

		return name
	}

	return ""
}

// knownEmpty returns an empty weight a station supplied earlier for a spool
// Materials has none for, or 0.
func (s *Service) knownEmpty(r *http.Request, id int64) float64 {
	raw, err := s.store.Get(r.Context(), "empty/"+strconv.FormatInt(id, 10))
	if err != nil {
		return 0
	}

	g, err := strconv.ParseFloat(string(raw), 64)
	if err != nil {
		return 0
	}

	return g
}

func (s *Service) rememberEmpty(r *http.Request, id int64, grams float64) {
	_ = s.store.Put(r.Context(), "empty/"+strconv.FormatInt(id, 10), []byte(strconv.FormatFloat(grams, 'f', 1, 64)))
}

func (s *Service) getSpool(w http.ResponseWriter, r *http.Request) {
	id, ok := pathID(w, r)
	if !ok {
		return
	}

	sp, err := s.spoolByID(r, id)
	if err != nil {
		fromMaterials(w, err)

		return
	}

	_, tagged := s.linkOfSpool(r, id)
	v := viewOf(sp, tagged)

	if v.EmptyG <= 0 {
		v.EmptyG = s.knownEmpty(r, id)
	}

	answer(w, http.StatusOK, map[string]any{"spool": v})
}

// Limits of the weights and ids a station sends. A gross weight in the live
// state may be a little below zero while the scale settles after a tare.
const (
	maxGrossG   = 20000
	minStateG   = -2000
	maxLocation = 1<<31 - 1
	// No load cell on a station reads a tonne: beyond that a number is not
	// a reading at all and is refused.
	maxReadingG = 1_000_000
)

// within tells whether v is a number from lo to hi.
func within(v, lo, hi float64) bool {
	return !math.IsNaN(v) && !math.IsInf(v, 0) && v >= lo && v <= hi
}
