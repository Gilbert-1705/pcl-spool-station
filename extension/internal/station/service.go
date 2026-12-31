// Package station serves the station's device API and the page's API, keeps
// the live state of every station and the links between tags and spools.
package station

import (
	"context"
	"crypto/ecdsa"
	"crypto/rand"
	"encoding/hex"
	"encoding/json"
	"errors"
	"net/http"
	"regexp"
	"strings"
	"sync"
	"time"

	"github.com/gilbert-1705/pcl-spool-station/internal/materials"
	"github.com/prusa3d/prusa-connect/sdk/routesapi"
)

// Store is the key/value store the host keeps for the module. Keys are
// "station/<id>", "pair/<id>", "tag/<uid>", "empty/<spool>", "lang/<code>"
// and "skin/<id>".
type Store interface {
	Get(ctx context.Context, key string) ([]byte, error)
	Put(ctx context.Context, key string, value []byte) error
	Delete(ctx context.Context, key string) error
	List(ctx context.Context, prefix string) ([]string, error)
}

// ErrNoRecord is what a Store returns for a missing key.
var ErrNoRecord = errors.New("station: no record")

// EmptyWeight is a preset for an empty spool, offered on the station.
type EmptyWeight struct {
	Label string  `json:"label"`
	Grams float64 `json:"grams"`
}

// Settings are the module options.
type Settings struct {
	EmptyWeights []EmptyWeight `json:"empty_weights"`
	// FirmwarePublicKey is the ECDSA P-384 public key firmware images are
	// signed with, as PEM or base64 DER. Empty: no firmware uploads.
	FirmwarePublicKey string `json:"firmware_public_key"`
}

// DefaultSettings are used until the host configures the module.
func DefaultSettings() Settings {
	return Settings{EmptyWeights: []EmptyWeight{
		{Label: "Prusament (cardboard)", Grams: 193},
		{Label: "Plastic 1 kg", Grams: 250},
		{Label: "Cardboard 1 kg", Grams: 140},
	}}
}

// Live is the latest state a station posted.
type Live struct {
	Station  string    `json:"station"`
	GrossG   float64   `json:"gross_g"`
	Stable   bool      `json:"stable"`
	TagUID   string    `json:"tag_uid,omitempty"`
	Screen   string    `json:"screen,omitempty"`
	SpoolID  int64     `json:"spool_id,omitempty"`
	SeenAt   time.Time `json:"seen_at"`
	Online   bool      `json:"online"`
	Firmware string    `json:"firmware,omitempty"`
}

// Selection is a choice made on the page, waiting for the station.
type Selection struct {
	Kind     string `json:"kind"` // "spool" or "material"
	SpoolID  int64  `json:"spool_id,omitempty"`
	Material string `json:"material,omitempty"`
}

// Record is what the module keeps about a station.
type Record struct {
	ID        string    `json:"id"`
	Name      string    `json:"name"`
	Lang      string    `json:"lang"`
	Skin      string    `json:"skin"`
	Firmware  string    `json:"firmware"`
	FirstSeen time.Time `json:"first_seen"`
	LastSeen  time.Time `json:"last_seen"`
}

// Link ties a tag to a spool.
type Link struct {
	UID       string    `json:"uid"`
	SpoolID   int64     `json:"spool_id"`
	SpoolUUID string    `json:"spool_uuid"`
	Station   string    `json:"station"`
	WrittenAt time.Time `json:"written_at"`
}

type plan struct {
	token   string
	station string
	uid     string
	spool   materials.Spool
	image   []byte
	expires time.Time
}

// Service is the module's logic. Its zero value is not usable; call New.
type Service struct {
	materials *materials.Client
	store     Store
	now       func() time.Time

	mu        sync.Mutex
	settings  Settings
	live      map[string]*Live
	selection map[string]Selection
	plans     map[string]*plan
	pendings  map[string]*pending
	lockouts  map[string]lockout
	dataDir   string           // the data directory the operator granted, or ""
	fwKey     *ecdsa.PublicKey // from Settings.FirmwarePublicKey, nil for none
}

// New builds a service.
func New(m *materials.Client, store Store, now func() time.Time) *Service {
	if now == nil {
		now = time.Now
	}

	return &Service{
		materials: m,
		store:     store,
		now:       now,
		settings:  DefaultSettings(),
		live:      map[string]*Live{},
		selection: map[string]Selection{},
		plans:     map[string]*plan{},
		pendings:  map[string]*pending{},
		lockouts:  map[string]lockout{},
	}
}

// Configure replaces the settings.
func (s *Service) Configure(set Settings) {
	if len(set.EmptyWeights) == 0 {
		set.EmptyWeights = DefaultSettings().EmptyWeights
	}

	key, _ := ParseFirmwareKey(set.FirmwarePublicKey) // checked in Configure of main.go

	s.mu.Lock()
	s.settings = set
	s.fwKey = key
	s.mu.Unlock()
}

// How long a station counts as online after its last state, and how long a
// write plan stays valid.
const (
	onlineFor = 30 * time.Second
	planFor   = 10 * time.Minute
)

var stationID = regexp.MustCompile(`^st_[0-9a-f]{12}$`)

// validStation reports whether id is a station id as the firmware makes them.
func validStation(id string) bool { return stationID.MatchString(id) }

var tagUID = regexp.MustCompile(`^[0-9A-F]{16}$`)

// normalUID returns the UID in upper-case hex, or "" when it is not an 8-byte
// NFC-V UID.
func normalUID(uid string) string {
	u := strings.ToUpper(strings.TrimSpace(uid))
	if !tagUID.MatchString(u) {
		return ""
	}

	return u
}

func token(prefix string) string {
	var b [12]byte

	_, _ = rand.Read(b[:])

	return prefix + hex.EncodeToString(b[:])
}

func (s *Service) record(ctx context.Context, id string) (Record, error) {
	var rec Record

	if !validStation(id) {
		return rec, ErrNoRecord
	}

	raw, err := s.store.Get(ctx, "station/"+id)
	if err != nil {
		return rec, err
	}

	if json.Unmarshal(raw, &rec) != nil {
		return Record{}, errBadRecord
	}

	return rec, nil
}

// errBadRecord is a stored station record that cannot be read as one.
var errBadRecord = errors.New("station: the stored station is damaged")

// unread tells whether a record may be there but the store did not give it,
// as opposed to one that is missing or damaged and may be written anew.
func unread(err error) bool {
	return err != nil && !errors.Is(err, ErrNoRecord) && !errors.Is(err, errBadRecord)
}

func (s *Service) putJSON(ctx context.Context, key string, v any) error {
	raw, err := json.Marshal(v)
	if err != nil {
		return err
	}

	return s.store.Put(ctx, key, raw)
}

func (s *Service) link(ctx context.Context, uid string) (Link, bool) {
	raw, err := s.store.Get(ctx, "tag/"+uid)
	if err != nil {
		return Link{}, false
	}

	var l Link
	if json.Unmarshal(raw, &l) != nil {
		return Link{}, false
	}

	return l, true
}

// Handler serves both APIs. Paths are relative to the module mount.
func (s *Service) Handler() http.Handler {
	mux := http.NewServeMux()

	mux.HandleFunc("POST /device/v1/hello", s.hello)
	mux.HandleFunc("POST /device/v1/state", s.state)
	mux.HandleFunc("POST /device/v1/tags/read", s.readTag)
	mux.HandleFunc("POST /device/v1/tags/plan", s.planTag)
	mux.HandleFunc("POST /device/v1/tags/confirm", s.confirmTag)
	mux.HandleFunc("GET /device/v1/materials", s.listMaterials)
	mux.HandleFunc("GET /device/v1/spools", s.listSpools)
	mux.HandleFunc("GET /device/v1/printers", s.listPrinters)
	mux.HandleFunc("POST /device/v1/spools", s.createSpool)
	mux.HandleFunc("GET /device/v1/spools/{id}", s.getSpool)
	mux.HandleFunc("POST /device/v1/spools/{id}/weigh", s.weigh)
	mux.HandleFunc("POST /device/v1/spools/{id}/assign", s.assign)
	mux.HandleFunc("DELETE /device/v1/spools/{id}/assign", s.unassign)
	mux.HandleFunc("GET /device/v1/assets", s.deviceAssets)
	mux.HandleFunc("GET /device/v1/languages/{code}", s.deviceLanguage)
	mux.HandleFunc("GET /device/v1/skins/{id}", s.deviceSkin)
	mux.HandleFunc("PATCH /device/v1/station", s.devicePrefs)
	mux.HandleFunc("POST /device/v1/empty-weights", s.deviceSaveEmpty)
	mux.HandleFunc("POST /device/v1/firmware/chunk", s.deviceFirmwareChunk)
	mux.HandleFunc("POST /device/v1/firmware/result", s.deviceFirmwareResult)

	mux.HandleFunc("GET /stations", s.pageStations)
	mux.HandleFunc("PATCH /stations/{id}", s.pageRename)
	mux.HandleFunc("DELETE /stations/{id}", s.pageForget)
	mux.HandleFunc("POST /stations/{id}/select", s.pageSelect)
	mux.HandleFunc("POST /stations/{id}/pair", s.pagePair)
	mux.HandleFunc("DELETE /stations/{id}/pair", s.pageUnpair)
	mux.HandleFunc("DELETE /stations/{id}/select", s.pageUnselect)
	mux.HandleFunc("GET /assets", s.pageAssets)
	mux.HandleFunc("GET /languages/{code}", s.pageGetLanguage)
	mux.HandleFunc("PUT /languages/{code}", s.pagePutLanguage)
	mux.HandleFunc("DELETE /languages/{code}", s.pageDelete("lang"))
	mux.HandleFunc("GET /skins/{id}", s.pageGetSkin)
	mux.HandleFunc("PUT /skins/{id}", s.pagePutSkin)
	mux.HandleFunc("DELETE /skins/{id}", s.pageDelete("skin"))
	mux.HandleFunc("GET /empty-weights", s.pageEmpty)
	mux.HandleFunc("DELETE /empty-weights/{id}", s.pageDeleteEmpty)
	mux.HandleFunc(FirmwareUploadMethod+" "+FirmwareUploadPath, s.pageUploadFirmware)
	mux.HandleFunc("DELETE /stations/{id}/firmware", s.pageWithdrawFirmware)

	return guard(needPerson(mux))
}

// needPerson refuses a request that does not name the person the host
// authorized. Prusa Connect Local always passes one for a signed-in person or
// a token; a request without one did not come through the host's checks.
func needPerson(next http.Handler) http.Handler {
	return http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if hasPerson(w, r) {
			next.ServeHTTP(w, r)
		}
	})
}

// hasPerson refuses a request without a person and tells whether it went
// on. needPerson does this for every route; the routes that change data call
// it again themselves, so the check stays in place if a route is ever served
// another way.
func hasPerson(w http.ResponseWriter, r *http.Request) bool {
	if routesapi.PrincipalOf(r) == "" {
		problem(w, http.StatusForbidden, CodeNoPerson, "No person behind the request", "", nil)

		return false
	}

	return true
}

// guard adds the headers every answer carries: no content sniffing, no
// caching of answers that may hold tokens' spools or station state.
func guard(next http.Handler) http.Handler {
	return http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		w.Header().Set("X-Content-Type-Options", "nosniff")
		w.Header().Set("Cache-Control", "no-store")
		next.ServeHTTP(w, r)
	})
}
