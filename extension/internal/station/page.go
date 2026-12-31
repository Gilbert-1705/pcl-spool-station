package station

import (
	"net/http"
	"sort"
	"strings"
	"unicode/utf8"

	"github.com/gilbert-1705/pcl-spool-station/internal/materials"
	"github.com/prusa3d/prusa-connect/sdk/routesapi"
)

// StationView is one station as the page lists it.
type StationView struct {
	Record
	Live      *Live         `json:"live"`
	Selection *Selection    `json:"selection"`
	Pairing   PairingView   `json:"pairing"`
	Update    *firmwareView `json:"update,omitempty"`
}

func (s *Service) pageStations(w http.ResponseWriter, r *http.Request) {
	keys, err := s.store.List(r.Context(), "station/")
	if err != nil {
		storeFailed(w, "The stations could not be read")

		return
	}

	out := []StationView{}
	now := s.now()

	for _, k := range keys {
		rec, err := s.record(r.Context(), strings.TrimPrefix(k, "station/"))
		if err != nil {
			continue
		}

		v := StationView{
			Record: rec, Pairing: s.pairingView(r.Context(), rec.ID, routesapi.PrincipalOf(r)),
			Update: s.firmwareViewOf(r.Context(), rec.ID),
		}

		s.mu.Lock()
		if l, ok := s.live[rec.ID]; ok {
			cp := *l
			cp.Online = now.Sub(l.SeenAt) < onlineFor
			v.Live = &cp
		}

		if sel, ok := s.selection[rec.ID]; ok {
			cp := sel
			v.Selection = &cp
		}
		s.mu.Unlock()

		out = append(out, v)
	}

	sort.Slice(out, func(i, j int) bool { return out[i].Name < out[j].Name })
	answer(w, http.StatusOK, map[string]any{"stations": out})
}

type renameIn struct {
	Name *string `json:"name"`
	Lang *string `json:"lang"`
	Skin *string `json:"skin"`
}

func (s *Service) pageRename(w http.ResponseWriter, r *http.Request) {
	if !hasPerson(w, r) {
		return
	}

	id := r.PathValue("id")

	rec, err := s.record(r.Context(), id)
	if err != nil {
		problem(w, http.StatusNotFound, CodeUnknownStation, "No such station", id, nil)

		return
	}

	if !s.mayChange(w, r, id) {
		return
	}

	var in renameIn
	if !decode(w, r, &in) {
		return
	}

	if in.Name != nil {
		name := strings.TrimSpace(*in.Name)
		if name == "" || utf8.RuneCountInString(name) > 40 {
			badRequest(w, "a name is 1 to 40 characters")

			return
		}

		rec.Name = name
	}

	if err := s.setPrefs(r.Context(), &rec, in.Lang, in.Skin); err != nil {
		problem(w, http.StatusNotFound, CodeUnknownAsset, "No such language or skin", "", nil)

		return
	}

	if err := s.putJSON(r.Context(), "station/"+id, rec); err != nil {
		storeFailed(w, "The station could not be stored")

		return
	}

	answer(w, http.StatusOK, rec)
}

func (s *Service) pageSelect(w http.ResponseWriter, r *http.Request) {
	if !hasPerson(w, r) {
		return
	}

	id := r.PathValue("id")

	if _, err := s.record(r.Context(), id); err != nil {
		problem(w, http.StatusNotFound, CodeUnknownStation, "No such station", id, nil)

		return
	}

	if !s.mayChange(w, r, id) {
		return
	}

	var sel Selection
	if !decode(w, r, &sel) {
		return
	}

	// The station opens what is chosen here and, with "Save weight by itself"
	// on, books weights to it. So the choice must be a spool or material the
	// person choosing may see in Materials, looked up as that person.
	principal := routesapi.PrincipalOf(r)

	switch {
	case sel.Kind == "spool" && sel.SpoolID > 0:
		sel.Material = ""

		if _, err := s.materials.FindSpool(r.Context(), principal, func(sp materials.Spool) bool {
			return sp.ID == sel.SpoolID
		}); err != nil {
			fromMaterials(w, err)

			return
		}
	case sel.Kind == "material" && sel.Material != "" && len(sel.Material) <= 64:
		sel.SpoolID = 0

		if _, err := s.materials.Material(r.Context(), principal, sel.Material); err != nil {
			fromMaterials(w, err)

			return
		}
	default:
		badRequest(w, `kind "spool" with spool_id, or kind "material" with material`)

		return
	}

	s.mu.Lock()
	s.selection[id] = sel
	s.mu.Unlock()

	answer(w, http.StatusAccepted, sel)
}

func (s *Service) pageUnselect(w http.ResponseWriter, r *http.Request) {
	if !hasPerson(w, r) {
		return
	}

	id := r.PathValue("id")

	if _, err := s.record(r.Context(), id); err != nil {
		problem(w, http.StatusNotFound, CodeUnknownStation, "No such station", id, nil)

		return
	}

	if !s.mayChange(w, r, id) {
		return
	}

	s.mu.Lock()
	delete(s.selection, id)
	s.mu.Unlock()

	w.WriteHeader(http.StatusNoContent)
}

// mayChange lets the person who paired a station change it (its name, look
// and selection), as only that person may unpair it or update its firmware.
// A station not paired, or paired before pairings named a person, may be
// changed by anyone who operates the module, as it may be paired by anyone.
func (s *Service) mayChange(w http.ResponseWriter, r *http.Request, id string) bool {
	p, ok, err := s.pairing(r.Context(), id)
	if err != nil {
		pairingFailed(w)

		return false
	}

	if !ok || p.PairedBy == "" || p.PairedBy == routesapi.PrincipalOf(r) {
		return true
	}

	problem(w, http.StatusForbidden, CodeNotYourPairing, "Only the person who paired the station can change it", "", nil)

	return false
}
