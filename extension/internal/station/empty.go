package station

import (
	"context"
	"crypto/rand"
	"encoding/hex"
	"encoding/json"
	"errors"
	"net/http"
	"strings"
	"time"
	"unicode"
	"unicode/utf8"

	"github.com/prusa3d/prusa-connect/sdk/routesapi"
)

// Empty spool weights a station weighed and saved under a name. Materials
// takes an empty weight only when a spool is made, so these are kept by the
// module, in one record, and offered on every station after the presets of
// the module options.
const (
	emptyKey        = "empty-weights"
	maxSaved        = 30
	maxLabelRunes   = 32
	minEmptyG       = 5.0
	maxEmptyG       = 2000.0
	savedIDHexBytes = 4
)

// SavedEmptyWeight is one weighed empty spool.
type SavedEmptyWeight struct {
	ID      string    `json:"id"`
	Label   string    `json:"label"`
	Grams   float64   `json:"grams"`
	Station string    `json:"station"`
	By      string    `json:"by,omitempty"`
	At      time.Time `json:"at"`
}

type emptyIn struct {
	Station string  `json:"station"`
	Key     string  `json:"key"`
	Label   string  `json:"label"`
	Grams   float64 `json:"grams"`
}

// cleanLabel trims a name and refuses one that is empty, too long or holds
// control characters.
func cleanLabel(s string) (string, bool) {
	s = strings.TrimSpace(s)
	if s == "" || !utf8.ValidString(s) || utf8.RuneCountInString(s) > maxLabelRunes {
		return "", false
	}

	for _, r := range s {
		if unicode.IsControl(r) {
			return "", false
		}
	}

	return s, true
}

func (s *Service) savedEmpty(ctx context.Context) ([]SavedEmptyWeight, error) {
	raw, err := s.store.Get(ctx, emptyKey)
	if errors.Is(err, ErrNoRecord) {
		return nil, nil
	}

	if err != nil {
		return nil, err
	}

	var out []SavedEmptyWeight
	if json.Unmarshal(raw, &out) != nil {
		return nil, nil
	}

	return out, nil
}

// emptyWeights is what a station offers: the presets of the options, then
// the saved ones. A saved name replaces a preset of the same name.
func (s *Service) emptyWeights(ctx context.Context) []EmptyWeight {
	s.mu.Lock()
	presets := append([]EmptyWeight(nil), s.settings.EmptyWeights...)
	s.mu.Unlock()

	saved, _ := s.savedEmpty(ctx)

	out := make([]EmptyWeight, 0, len(presets)+len(saved))

	for _, p := range presets {
		if !hasLabel(saved, p.Label) {
			out = append(out, p)
		}
	}

	for _, w := range saved {
		out = append(out, EmptyWeight{Label: w.Label, Grams: w.Grams})
	}

	return out
}

func hasLabel(saved []SavedEmptyWeight, label string) bool {
	for _, w := range saved {
		if strings.EqualFold(w.Label, label) {
			return true
		}
	}

	return false
}

// deviceSaveEmpty keeps an empty spool a station weighed. The same name
// again replaces the earlier weight.
func (s *Service) deviceSaveEmpty(w http.ResponseWriter, r *http.Request) {
	var in emptyIn
	if !decode(w, r, &in) {
		return
	}

	if !s.authStation(w, r, in.Station, in.Key) {
		return
	}

	label, ok := cleanLabel(in.Label)
	if !ok {
		badRequest(w, "label must be 1 to 32 characters, without control characters")

		return
	}

	if in.Grams < minEmptyG || in.Grams > maxEmptyG {
		badRequest(w, "grams must be 5 to 2000")

		return
	}

	saved, err := s.savedEmpty(r.Context())
	if err != nil {
		storeFailed(w, "The empty weights could not be read")

		return
	}

	entry := SavedEmptyWeight{
		Label: label, Grams: round1(in.Grams), Station: in.Station,
		By: routesapi.PrincipalOf(r), At: s.now().UTC(),
	}

	replaced := false

	for i := range saved {
		if strings.EqualFold(saved[i].Label, label) {
			entry.ID = saved[i].ID
			saved[i] = entry
			replaced = true

			break
		}
	}

	if !replaced {
		if len(saved) >= maxSaved {
			problem(w, http.StatusConflict, CodeTooManyEmpty, "Too many saved empty weights",
				"Delete one on the page first.", map[string]any{"max": maxSaved})

			return
		}

		entry.ID = newSavedID()
		saved = append(saved, entry)
	}

	if err := s.putJSON(r.Context(), emptyKey, saved); err != nil {
		storeFailed(w, "The empty weight could not be stored")

		return
	}

	answer(w, http.StatusOK, map[string]any{"empty_weights": s.emptyWeights(r.Context())})
}

func newSavedID() string {
	b := make([]byte, savedIDHexBytes)
	_, _ = rand.Read(b)

	return "ew_" + hex.EncodeToString(b)
}

// pageEmpty lists the presets of the options and the saved weights.
func (s *Service) pageEmpty(w http.ResponseWriter, r *http.Request) {
	saved, err := s.savedEmpty(r.Context())
	if err != nil {
		storeFailed(w, "The empty weights could not be read")

		return
	}

	if saved == nil {
		saved = []SavedEmptyWeight{}
	}

	s.mu.Lock()
	presets := append([]EmptyWeight(nil), s.settings.EmptyWeights...)
	s.mu.Unlock()

	answer(w, http.StatusOK, map[string]any{"presets": presets, "saved": saved})
}

// pageDeleteEmpty deletes one saved weight.
func (s *Service) pageDeleteEmpty(w http.ResponseWriter, r *http.Request) {
	if !hasPerson(w, r) {
		return
	}

	id := r.PathValue("id")

	saved, err := s.savedEmpty(r.Context())
	if err != nil {
		storeFailed(w, "The empty weights could not be read")

		return
	}

	kept := saved[:0]
	found := false

	for _, e := range saved {
		if e.ID == id {
			found = true

			continue
		}

		kept = append(kept, e)
	}

	if !found {
		problem(w, http.StatusNotFound, CodeUnknownEmpty, "No saved empty weight with this id", id, nil)

		return
	}

	if err := s.putJSON(r.Context(), emptyKey, kept); err != nil {
		storeFailed(w, "The empty weight could not be deleted")

		return
	}

	w.WriteHeader(http.StatusNoContent)
}
