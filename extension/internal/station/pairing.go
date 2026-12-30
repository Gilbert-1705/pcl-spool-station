package station

import (
	"context"
	"crypto/sha256"
	"crypto/subtle"
	"encoding/hex"
	"encoding/json"
	"errors"
	"net/http"
	"regexp"
	"strings"
	"time"

	"github.com/prusa3d/prusa-connect/sdk/routesapi"
)

// Pairing binds a station to a key only it holds. The station makes a random
// 32-byte key once and sends it in the body of every request that speaks for
// the station. The module keeps only the key's SHA-256, under "pair/<id>".
//
// A station without a stored pairing shows a 6-digit code it made itself and
// sends it with its key in hello. A person enters that code on the page; only
// then is the key's hash stored. So a station is paired only by someone who
// can see its screen, and nobody without the key can speak for it after.
//
// The key travels inside the request body because a module only gets the
// default request headers (routesapi.GrantedRequestHeaders); the body is
// protected by TLS like the API token.

// Pairing is the stored pairing of a station.
type Pairing struct {
	KeyHash  string    `json:"key_hash"`
	PairedAt time.Time `json:"paired_at"`
	PairedBy string    `json:"paired_by"`
}

// PairingView is a station's pairing as the page sees it. It never holds the
// key or its hash.
type PairingView struct {
	State       string     `json:"state"` // "paired", "pending", "none" or "unknown" (could not be read)
	PairedAt    *time.Time `json:"paired_at,omitempty"`
	PairedByYou bool       `json:"paired_by_you,omitempty"`
	// ByOther is set when someone else paired the station: only that person
	// may rename it, change its look or selection, unpair it or update it.
	ByOther        bool       `json:"by_other,omitempty"`
	PendingExpires *time.Time `json:"pending_expires,omitempty"`
}

type pending struct {
	keyHash  [32]byte
	code     string
	expires  time.Time
	attempts int
}

// lockout is a station whose code was guessed wrong too often: no pairing
// until the time, and the code that was guessed at is not taken again.
type lockout struct {
	until time.Time
	code  string
}

const (
	pairFor      = 10 * time.Minute
	pairAttempts = 5
	pairLockFor  = 10 * time.Minute
)

var (
	stationKey = regexp.MustCompile(`^[0-9a-f]{64}$`)
	pairCode   = regexp.MustCompile(`^[0-9]{6}$`)
)

func keyHash(key string) [32]byte { return sha256.Sum256([]byte(key)) }

// errBadPairing is a stored pairing that cannot be read as one.
var errBadPairing = errors.New("station: the stored pairing is damaged")

// pairing reads a station's pairing. Only a missing record means "not
// paired" (false without an error). A store that does not answer or a damaged
// record is an error: the station may well be paired, so callers refuse and
// change nothing.
func (s *Service) pairing(ctx context.Context, id string) (Pairing, bool, error) {
	raw, err := s.store.Get(ctx, "pair/"+id)
	if errors.Is(err, ErrNoRecord) {
		return Pairing{}, false, nil
	}

	if err != nil {
		return Pairing{}, false, err
	}

	var p Pairing
	if json.Unmarshal(raw, &p) != nil || p.KeyHash == "" {
		return Pairing{}, false, errBadPairing
	}

	return p, true, nil
}

// pairingFailed answers a request whose station's pairing could not be read.
func pairingFailed(w http.ResponseWriter) {
	storeFailed(w, "The pairing of the station could not be read")
}

// keyMatches compares a station's key with a stored hash in constant time.
func keyMatches(p Pairing, key string) bool {
	want, err := hex.DecodeString(p.KeyHash)
	if err != nil || len(want) != sha256.Size || !stationKey.MatchString(key) {
		return false
	}

	got := keyHash(key)

	return subtle.ConstantTimeCompare(want, got[:]) == 1
}

// authStation checks that a request speaks for a paired station with its
// key. It answers the problem itself and reports false when not.
func (s *Service) authStation(w http.ResponseWriter, r *http.Request, id, key string) bool {
	if !validStation(id) {
		badRequest(w, "station must be st_ and 12 hex digits")

		return false
	}

	p, paired, err := s.pairing(r.Context(), id)
	if err != nil {
		pairingFailed(w)

		return false
	}

	if !paired {
		problem(w, http.StatusForbidden, CodePairingRequired, "The station is not paired",
			"Say hello with a pairing code and enter it on the page.", nil)

		return false
	}

	if !keyMatches(p, key) {
		problem(w, http.StatusForbidden, CodeKeyRefused, "The station key is not the paired one",
			"Unpair the station on the page and pair it again.", nil)

		return false
	}

	return true
}

// offerPairing keeps a station's pairing request until the page confirms it.
// A newer request for the same station replaces an older one, but keeps the
// count of wrong codes when the code is the same. It reports false when the
// code was guessed at too often: the station must show a new one.
func (s *Service) offerPairing(id, key, code string) bool {
	s.mu.Lock()
	defer s.mu.Unlock()

	s.dropExpiredPairings()

	if l, ok := s.lockouts[id]; ok && l.code == code {
		return false
	}

	attempts := 0
	if old, ok := s.pendings[id]; ok && old.code == code {
		attempts = old.attempts
	}

	s.pendings[id] = &pending{keyHash: keyHash(key), code: code, expires: s.now().Add(pairFor), attempts: attempts}

	return true
}

// dropExpiredPairings forgets old requests and ended lockouts. Hold s.mu.
func (s *Service) dropExpiredPairings() {
	now := s.now()
	for id, p := range s.pendings {
		if now.After(p.expires) {
			delete(s.pendings, id)
		}
	}

	for id, l := range s.lockouts {
		if now.After(l.until) {
			delete(s.lockouts, id)
		}
	}
}

func (s *Service) pairingView(ctx context.Context, id, principal string) PairingView {
	p, paired, err := s.pairing(ctx, id)
	if err != nil {
		return PairingView{State: "unknown"}
	}

	if paired {
		at := p.PairedAt

		return PairingView{
			State: "paired", PairedAt: &at,
			PairedByYou: p.PairedBy != "" && p.PairedBy == principal,
			ByOther:     p.PairedBy != "" && p.PairedBy != principal,
		}
	}

	s.mu.Lock()
	defer s.mu.Unlock()

	if p, ok := s.pendings[id]; ok && !s.now().After(p.expires) {
		exp := p.expires

		return PairingView{State: "pending", PendingExpires: &exp}
	}

	return PairingView{State: "none"}
}

type pairIn struct {
	Code string `json:"code"`
}

// pagePair confirms a station's pairing request with the code its screen
// shows. Five wrong codes drop the request and block pairing that station for
// ten minutes; the station must then show a new code.
func (s *Service) pagePair(w http.ResponseWriter, r *http.Request) {
	id := r.PathValue("id")
	if !validStation(id) {
		problem(w, http.StatusNotFound, CodeUnknownStation, "No such station", id, nil)

		return
	}

	var in pairIn
	if !decode(w, r, &in) {
		return
	}

	_, paired, err := s.pairing(r.Context(), id)
	if err != nil {
		pairingFailed(w)

		return
	}

	if paired {
		problem(w, http.StatusConflict, CodeAlreadyPaired, "The station is paired already",
			"Unpair it first to pair it again.", nil)

		return
	}

	s.mu.Lock()
	s.dropExpiredPairings()

	if _, locked := s.lockouts[id]; locked {
		s.mu.Unlock()
		problem(w, http.StatusTooManyRequests, CodePairingLocked, "Too many wrong codes",
			"Pairing this station is blocked for ten minutes; it will show a new code.", nil)

		return
	}

	p, ok := s.pendings[id]
	if !ok {
		s.mu.Unlock()
		problem(w, http.StatusNotFound, CodeNoPairing, "The station is not asking to be paired",
			"Open the station; it shows a code while it waits.", nil)

		return
	}

	if !pairCode.MatchString(in.Code) || subtle.ConstantTimeCompare([]byte(in.Code), []byte(p.code)) != 1 {
		p.attempts++
		if p.attempts >= pairAttempts {
			delete(s.pendings, id)
			s.lockouts[id] = lockout{until: s.now().Add(pairLockFor), code: p.code}
		}
		s.mu.Unlock()
		problem(w, http.StatusBadRequest, CodeWrongPairingCode, "The code is not the one on the station", "", nil)

		return
	}

	hash := p.keyHash
	delete(s.pendings, id)
	s.mu.Unlock()

	rec := Pairing{KeyHash: hex.EncodeToString(hash[:]), PairedAt: s.now().UTC(), PairedBy: routesapi.PrincipalOf(r)}
	if err := s.putJSON(r.Context(), "pair/"+id, rec); err != nil {
		storeFailed(w, "The pairing could not be stored")

		return
	}

	answer(w, http.StatusOK, s.pairingView(r.Context(), id, routesapi.PrincipalOf(r)))
}

// pageUnpair removes a station's pairing. Only the person who paired it may;
// a pairing stored without a person may be removed by anyone who operates
// the module.
func (s *Service) pageUnpair(w http.ResponseWriter, r *http.Request) {
	id := r.PathValue("id")

	p, ok, err := s.pairing(r.Context(), id)
	if err != nil {
		pairingFailed(w)

		return
	}

	if !ok {
		problem(w, http.StatusNotFound, CodeNoPairing, "The station is not paired", id, nil)

		return
	}

	if p.PairedBy != "" && p.PairedBy != routesapi.PrincipalOf(r) {
		problem(w, http.StatusForbidden, CodeNotYourPairing, "Only the person who paired the station can unpair it", "", nil)

		return
	}

	if err := s.store.Delete(r.Context(), "pair/"+id); err != nil {
		storeFailed(w, "The pairing could not be removed")

		return
	}

	answer(w, http.StatusOK, s.pairingView(r.Context(), id, routesapi.PrincipalOf(r)))
}

// At most this many stations may wait to be paired. A waiting station not
// heard from for a day is forgotten when room is needed: one that is still
// on asks again within seconds.
const (
	maxUnpaired   = 16
	unpairedStale = 24 * time.Hour
)

// roomForUnpaired tells whether a station that is not paired may be noted
// and offered pairing. A station the module already lists always may; a new
// one only while fewer than maxUnpaired stations wait. A station whose
// pairing cannot be read is never forgotten.
func (s *Service) roomForUnpaired(ctx context.Context, id string) (bool, error) {
	if _, err := s.record(ctx, id); err == nil {
		return true, nil
	}

	keys, err := s.store.List(ctx, "station/")
	if err != nil {
		return false, err
	}

	now, waiting := s.now(), 0

	for _, key := range keys {
		other := strings.TrimPrefix(key, "station/")

		_, paired, err := s.pairing(ctx, other)
		if err != nil && !errors.Is(err, errBadPairing) {
			return false, err
		}

		// A damaged pairing is still one: it does not wait and is kept.
		if err != nil || paired {
			continue
		}

		if rec, err := s.record(ctx, other); err == nil && now.Sub(rec.LastSeen) > unpairedStale {
			_ = s.store.Delete(ctx, key)

			continue
		}

		waiting++
	}

	return waiting < maxUnpaired, nil
}

// pageForget removes a station that waits to be paired from the list, so it
// no longer takes one of the maxUnpaired places. Anyone who operates the
// module may, as anyone may pair it. A paired station is unpaired first; one
// whose pairing cannot be read stays. A station that is still on asks again
// and comes back.
func (s *Service) pageForget(w http.ResponseWriter, r *http.Request) {
	if !hasPerson(w, r) {
		return
	}

	id := r.PathValue("id")

	if _, err := s.record(r.Context(), id); errors.Is(err, ErrNoRecord) {
		problem(w, http.StatusNotFound, CodeUnknownStation, "No such station", id, nil)

		return
	}

	_, paired, err := s.pairing(r.Context(), id)
	if err != nil {
		pairingFailed(w)

		return
	}

	if paired {
		problem(w, http.StatusConflict, CodeAlreadyPaired, "The station is paired",
			"Unpair it first to remove it from the list.", nil)

		return
	}

	if err := s.store.Delete(r.Context(), "station/"+id); err != nil {
		storeFailed(w, "The station could not be removed")

		return
	}

	s.mu.Lock()
	delete(s.pendings, id)
	delete(s.live, id)
	delete(s.selection, id)
	s.mu.Unlock()

	w.WriteHeader(http.StatusNoContent)
}
