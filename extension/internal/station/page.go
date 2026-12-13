package station

import (
	"net/http"
	"sort"
	"strings"
	"unicode/utf8"

	"github.com/prusa3d/prusa-connect/sdk/routesapi"
)

// StationView is one station as the page lists it.
type StationView struct {
	Record
	Live      *Live       `json:"live"`
	Selection *Selection  `json:"selection"`
	Pairing   PairingView `json:"pairing"`
}

func (s *Service) pageStations(w http.ResponseWriter, r *http.Request) {
	keys, err := s.store.List(r.Context(), "station/")
	if err != nil {
		problem(w, http.StatusServiceUnavailable, CodeBadRequest, "The stations could not be read", err.Error(), nil)

		return
	}

	out := []StationView{}
	now := s.now()

	for _, k := range keys {
		rec, err := s.record(r.Context(), strings.TrimPrefix(k, "station/"))
		if err != nil {
			continue
		}

		v := StationView{Record: rec, Pairing: s.pairingView(r.Context(), rec.ID, routesapi.PrincipalOf(r))}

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
	id := r.PathValue("id")

	rec, err := s.record(r.Context(), id)
	if err != nil {
		problem(w, http.StatusNotFound, CodeUnknownStation, "No such station", id, nil)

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
		problem(w, http.StatusServiceUnavailable, CodeBadRequest, "The station could not be stored", err.Error(), nil)

		return
	}

	answer(w, http.StatusOK, rec)
}

func (s *Service) pageSelect(w http.ResponseWriter, r *http.Request) {
	id := r.PathValue("id")

	if _, err := s.record(r.Context(), id); err != nil {
		problem(w, http.StatusNotFound, CodeUnknownStation, "No such station", id, nil)

		return
	}

	var sel Selection
	if !decode(w, r, &sel) {
		return
	}

	switch {
	case sel.Kind == "spool" && sel.SpoolID > 0:
		sel.Material = ""
	case sel.Kind == "material" && sel.Material != "":
		sel.SpoolID = 0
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
	s.mu.Lock()
	delete(s.selection, r.PathValue("id"))
	s.mu.Unlock()

	w.WriteHeader(http.StatusNoContent)
}
