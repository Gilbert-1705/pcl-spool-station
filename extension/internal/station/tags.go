package station

import (
	"encoding/base64"
	"encoding/hex"
	"errors"
	"net/http"
	"strings"

	"github.com/prusa3d/prusa-connect/sdk/routesapi"

	"github.com/gilbert-1705/pcl-spool-station/internal/materials"
	"github.com/gilbert-1705/pcl-spool-station/internal/opt"
)

// MaterialView is what a tag says about its material.
type MaterialView struct {
	UUID  string `json:"uuid,omitempty"`
	Name  string `json:"name"`
	Brand string `json:"brand"`
	Type  string `json:"type"`
	Color string `json:"color,omitempty"`
}

// TagView is the answer to a tag read or a confirmed write.
type TagView struct {
	Format   opt.Format    `json:"format"`
	UID      string        `json:"uid"`
	Spool    *SpoolView    `json:"spool"`
	Material *MaterialView `json:"material"`
	Match    string        `json:"match"` // "link", "instance" or "none"
	Instance string        `json:"instance_uuid,omitempty"`
}

type tagIn struct {
	Station string `json:"station"`
	Key     string `json:"key"`
	UID     string `json:"uid"`
	Memory  string `json:"memory"`
	Spool   int64  `json:"spool"`
	Token   string `json:"token"`
}

// memory decodes the tag memory a station sent and checks its size: whole
// blocks, 64 bytes to 8 KiB.
func memory(w http.ResponseWriter, in tagIn) ([]byte, string, bool) {
	uid := normalUID(in.UID)
	if uid == "" || !strings.HasPrefix(uid, "E0") {
		badRequest(w, "uid must be the 8-byte NFC-V UID in hex, E0 first")

		return nil, "", false
	}

	mem, err := base64.StdEncoding.DecodeString(in.Memory)
	if err != nil || len(mem) < 64 || len(mem) > 8192 || len(mem)%opt.BlockSize != 0 {
		badRequest(w, "memory must be base64 of whole 4-byte blocks, 64 bytes to 8 KiB")

		return nil, "", false
	}

	return mem, uid, true
}

func (s *Service) readTag(w http.ResponseWriter, r *http.Request) {
	var in tagIn
	if !decode(w, r, &in) {
		return
	}

	if !s.authStation(w, r, in.Station, in.Key) {
		return
	}

	mem, uid, ok := memory(w, in)
	if !ok {
		return
	}

	view, err := s.viewTag(r, uid, mem)
	if err != nil {
		fromMaterials(w, err)

		return
	}

	answer(w, http.StatusOK, view)
}

// viewTag reads a tag memory and finds its spool: first by the recorded link
// of the UID, then by the instance_uuid on the tag.
func (s *Service) viewTag(r *http.Request, uid string, mem []byte) (TagView, error) {
	view := TagView{UID: uid, Match: "none"}

	parsed, err := opt.Parse(mem)
	if err != nil {
		// A damaged OpenPrintTag record can be written over; say what it is.
		view.Format = opt.FormatForeign

		return view, nil //nolint:nilerr // reported as a format, not an error.
	}

	view.Format = parsed.Format

	var onTag opt.Material

	if parsed.Format == opt.FormatOpenPrintTag {
		raw, _ := hex.DecodeString(uid)
		onTag = opt.DecodeMain(parsed.Main, raw)
		view.Instance = onTag.InstanceUUID.String()
		view.Material = &MaterialView{
			Name: onTag.Name, Brand: onTag.Brand, Type: onTag.Type, Color: onTag.ColorHex(),
		}

		if !onTag.MaterialUUID.IsZero() {
			view.Material.UUID = onTag.MaterialUUID.String()
		}
	}

	principal := routesapi.PrincipalOf(r)

	if l, ok := s.link(r.Context(), uid); ok {
		sp, err := s.materials.FindSpool(r.Context(), principal, func(sp materials.Spool) bool { return sp.ID == l.SpoolID })

		switch {
		case err == nil:
			v := viewOf(sp, true)
			view.Spool, view.Match = &v, "link"

			return view, nil
		case errors.Is(err, materials.ErrNotFound):
			// The spool was deleted: forget the link and fall through.
			_ = s.store.Delete(r.Context(), "tag/"+uid)
		default:
			return view, err
		}
	}

	if parsed.Format == opt.FormatOpenPrintTag && !onTag.InstanceUUID.IsZero() {
		want := onTag.InstanceUUID.String()

		sp, err := s.materials.FindSpool(r.Context(), principal, func(sp materials.Spool) bool {
			return strings.EqualFold(sp.UUID, want)
		})

		switch {
		case err == nil:
			v := viewOf(sp, true)
			view.Spool, view.Match = &v, "instance"
		case !errors.Is(err, materials.ErrNotFound):
			return view, err
		}
	}

	return view, nil
}

// materialOf fills what a tag says from a spool and its material.
func materialOf(sp materials.Spool, d materials.Detail) opt.Material {
	f := d.Fields()

	m := opt.Material{
		Class:            firstOf(f.Class, sp.Class, "FFF"),
		Type:             firstOf(f.Type, sp.Type),
		Name:             firstOf(f.Name, sp.MaterialName),
		Abbreviation:     f.Abbreviation,
		Brand:            firstOf(f.BrandName, sp.BrandName),
		ColorRGBA:        opt.ParseColor(firstOf(f.ColorRGBA, sp.ColorRGBA)),
		Density:          f.Density,
		TransmissionDist: f.TD,
		MinPrintTemp:     f.MinPrint, MaxPrintTemp: f.MaxPrint, PreheatTemp: f.Preheat,
		MinBedTemp: f.MinBed, MaxBedTemp: f.MaxBed,
		MinChamberTemp: f.MinChamber, MaxChamberTemp: f.MaxChamber, ChamberTemp: f.Chamber,
		DryingTemp: f.DryingTemp, DryingTimeMin: f.DryingTime,
		Tags: f.Tags,
	}

	if m.Density == 0 {
		m.Density = sp.Density
	}

	if diameter := sp.DiameterUM; diameter > 0 {
		m.FilamentDiameterMM = float64(diameter) / 1000
	} else if f.DiameterUM > 0 {
		m.FilamentDiameterMM = float64(f.DiameterUM) / 1000
	}

	m.InstanceUUID, _ = opt.ParseUUID(sp.UUID)
	m.MaterialUUID, _ = opt.ParseUUID(firstOf(sp.MaterialUUID, f.UUID))

	if m.Brand != "" {
		m.BrandUUID = opt.BrandUUID(m.Brand)
	}

	if sp.EmptyWeightG > 0 {
		m.EmptyContainerG = round1(sp.EmptyWeightG)
	}

	for _, p := range d.Packages {
		if p.UUID != "" && strings.EqualFold(p.UUID, sp.PackageUUID) {
			m.PackageUUID, _ = opt.ParseUUID(p.UUID)
			m.NominalNetWeightG = p.NetWeightG
		}
	}

	if m.NominalNetWeightG == 0 && sp.FullWeightG > sp.EmptyWeightG && sp.EmptyWeightG > 0 {
		m.ActualNetWeightG = round1(sp.FullWeightG - sp.EmptyWeightG)
	}

	return m
}

func firstOf(v ...string) string {
	for _, s := range v {
		if strings.TrimSpace(s) != "" {
			return s
		}
	}

	return ""
}

// buildImage lays out a tag for a material. When it does not fit, it drops
// the printing parameters and tags, which a printer can take from the
// material database, and tries again.
func buildImage(capacity int, m opt.Material) ([]byte, error) {
	main, err := opt.EncodeMain(m)
	if err == nil {
		if mem, _, err := opt.Build(capacity, main, opt.DefaultAuxSize); err == nil {
			return mem, nil
		}
	}

	slim := opt.Material{
		InstanceUUID: m.InstanceUUID, MaterialUUID: m.MaterialUUID, PackageUUID: m.PackageUUID, BrandUUID: m.BrandUUID,
		Class: m.Class, Type: m.Type, Name: m.Name, Brand: m.Brand, ColorRGBA: m.ColorRGBA,
		NominalNetWeightG: m.NominalNetWeightG, ActualNetWeightG: m.ActualNetWeightG, EmptyContainerG: m.EmptyContainerG,
	}

	main, err = opt.EncodeMain(slim)
	if err != nil {
		return nil, err
	}

	mem, _, err := opt.Build(capacity, main, opt.DefaultAuxSize)

	return mem, err
}

func (s *Service) planTag(w http.ResponseWriter, r *http.Request) {
	var in tagIn
	if !decode(w, r, &in) {
		return
	}

	if !s.authStation(w, r, in.Station, in.Key) {
		return
	}

	mem, uid, ok := memory(w, in)
	if !ok {
		return
	}

	if !validStation(in.Station) || in.Spool <= 0 {
		badRequest(w, "station and spool are required")

		return
	}

	principal := routesapi.PrincipalOf(r)

	sp, err := s.spoolByID(r, in.Spool)
	if err != nil {
		fromMaterials(w, err)

		return
	}

	detail, err := s.materials.Material(r.Context(), principal, sp.MaterialUUID)
	if err != nil && !errors.Is(err, materials.ErrNotFound) {
		fromMaterials(w, err)

		return
	}

	if sp.EmptyWeightG <= 0 {
		sp.EmptyWeightG = s.knownEmpty(r, sp.ID)
	}

	image, err := buildImage(len(mem), materialOf(sp, detail))
	if err != nil {
		problem(w, http.StatusConflict, CodeTagTooSmall, "The tag is too small for this spool's data", err.Error(),
			map[string]any{"capacity": len(mem)})

		return
	}

	p := &plan{
		token: token("pl_"), station: in.Station, uid: uid, spool: sp, image: image,
		expires: s.now().Add(planFor),
	}

	s.mu.Lock()
	s.dropExpiredPlans()
	s.plans[p.token] = p
	s.mu.Unlock()

	answer(w, http.StatusOK, map[string]any{
		"token":       p.token,
		"image":       base64.StdEncoding.EncodeToString(image),
		"first_block": 0,
		"block_size":  opt.BlockSize,
		"blocks":      len(image) / opt.BlockSize,
		"changed":     changedBlocks(mem, image),
	})
}

// changedBlocks lists the blocks whose bytes differ, so the station can skip
// the rest.
func changedBlocks(before, after []byte) []int {
	out := []int{}

	for b := 0; b*opt.BlockSize < len(after); b++ {
		lo, hi := b*opt.BlockSize, (b+1)*opt.BlockSize
		if hi > len(before) || string(before[lo:hi]) != string(after[lo:hi]) {
			out = append(out, b)
		}
	}

	return out
}

// dropExpiredPlans forgets plans past their time. Hold s.mu.
func (s *Service) dropExpiredPlans() {
	now := s.now()

	for k, p := range s.plans {
		if now.After(p.expires) {
			delete(s.plans, k)
		}
	}
}

func (s *Service) confirmTag(w http.ResponseWriter, r *http.Request) {
	var in tagIn
	if !decode(w, r, &in) {
		return
	}

	if !s.authStation(w, r, in.Station, in.Key) {
		return
	}

	mem, uid, ok := memory(w, in)
	if !ok {
		return
	}

	s.mu.Lock()
	s.dropExpiredPlans()
	p, found := s.plans[in.Token]

	if found && (p.uid != uid || p.station != in.Station) {
		found = false
	}

	if found {
		delete(s.plans, in.Token)
	}
	s.mu.Unlock()

	if !found {
		problem(w, http.StatusConflict, CodePlanExpired, "The write plan is unknown or expired", "Read the tag again.", nil)

		return
	}

	if len(mem) < len(p.image) {
		problem(w, http.StatusConflict, CodeTagVerifyFailed, "The tag reads back shorter than written", "",
			map[string]any{"block": len(mem) / opt.BlockSize})

		return
	}

	for b := 0; b*opt.BlockSize < len(p.image); b++ {
		lo, hi := b*opt.BlockSize, (b+1)*opt.BlockSize
		if string(mem[lo:hi]) != string(p.image[lo:hi]) {
			problem(w, http.StatusConflict, CodeTagVerifyFailed, "The tag does not read back what was written", "",
				map[string]any{"block": b})

			return
		}
	}

	// One tag per spool and one spool per tag: forget older links to either.
	if keys, err := s.store.List(r.Context(), "tag/"); err == nil {
		for _, k := range keys {
			if l, ok := s.link(r.Context(), strings.TrimPrefix(k, "tag/")); ok && l.SpoolID == p.spool.ID && l.UID != uid {
				_ = s.store.Delete(r.Context(), k)
			}
		}
	}

	link := Link{UID: uid, SpoolID: p.spool.ID, SpoolUUID: p.spool.UUID, Station: p.station, WrittenAt: s.now().UTC()}
	if err := s.putJSON(r.Context(), "tag/"+uid, link); err != nil {
		problem(w, http.StatusServiceUnavailable, CodeTagVerifyFailed, "The tag was written but its link could not be stored",
			err.Error(), nil)

		return
	}

	view, err := s.viewTag(r, uid, mem)
	if err != nil {
		fromMaterials(w, err)

		return
	}

	answer(w, http.StatusOK, view)
}
