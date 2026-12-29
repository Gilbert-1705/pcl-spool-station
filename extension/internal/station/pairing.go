package station

import (
	"context"
	"crypto/sha256"
	"crypto/subtle"
	"encoding/hex"
	"encoding/json"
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
	State       string     `json:"state"` // "paired", "pending" or "none"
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

func (s *Service) pairing(ctx context.Context, id string) (Pairing, bool) {
	var p Pairing

	raw, err := s.store.Get(ctx, "pair/"+id)
	if err != nil || json.Unmarshal(raw, &p) != nil || p.KeyHash == "" {
		return Pairing{}, false
	}

	return p, true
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

	p, paired := s.pairing(r.Context(), id)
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
	if p, ok := s.pairing(ctx, id); ok {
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

	if _, paired := s.pairing(r.Context(), id); paired {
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

	p, ok := s.pairing(r.Context(), id)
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
// one only while fewer than maxUnpaired stations wait.
func (s *Service) roomForUnpaired(ctx context.Context, id string) bool {
	if _, err := s.record(ctx, id); err == nil {
		return true
	}

	keys, err := s.store.List(ctx, "station/")
	if err != nil {
		return false
	}

	now, waiting := s.now(), 0

	for _, key := range keys {
		other := strings.TrimPrefix(key, "station/")
		if _, paired := s.pairing(ctx, other); paired {
			continue
		}

		if rec, err := s.record(ctx, other); err == nil && now.Sub(rec.LastSeen) > unpairedStale {
			_ = s.store.Delete(ctx, key)

			continue
		}

		waiting++
	}

	return waiting < maxUnpaired
}
