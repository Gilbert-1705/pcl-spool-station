package station

import (
	"bufio"
	"bytes"
	"context"
	"crypto/ecdsa"
	"crypto/elliptic"
	"crypto/sha256"
	"crypto/sha512"
	"crypto/x509"
	"encoding/base64"
	"encoding/hex"
	"encoding/json"
	"encoding/pem"
	"errors"
	"fmt"
	"io"
	"net/http"
	"os"
	"path/filepath"
	"regexp"
	"strings"
	"time"
	"unicode"

	"github.com/prusa3d/prusa-connect/sdk/routesapi"
)

// Firmware updates for the stations. A person uploads a signed image on the
// page for a station they paired; the extension checks it, keeps it in its
// data directory and offers it in the answer to state. The station fetches
// it in chunks, checks the signature itself, and reports the result.
//
// The upload is one file, made by firmware/tools/sign_firmware.py:
//
//	PSSFW1\n
//	{"version":"0.2.2","size":1234567,"sha256":"<hex>","signature":"<base64 DER>"}\n
//	<size bytes of firmware.bin>
//
// The signature is ECDSA P-384 with SHA-384 over FirmwareMessage. The station
// checks the same message with the public key built into it.

const (
	firmwareMagic    = "PSSFW1\n"
	maxHeaderBytes   = 1024
	maxFirmwareBytes = 0x400000 // one app slot of firmware/partitions.csv
	firmwareChunk    = 256 << 10
	espImageMagic    = 0xE9
	maxReasonRunes   = 120
)

// The routes of firmware updates, as module.yaml names the staged one.
const (
	FirmwareUploadMethod = http.MethodPut
	FirmwareUploadPath   = "/stations/{id}/firmware"
)

var versionPattern = regexp.MustCompile(`^[0-9]{1,4}\.[0-9]{1,4}\.[0-9]{1,4}$`)

// FirmwareMessage is what the signature covers: the version, the size and
// the SHA-256 of the image, so a signed image cannot be offered under another
// version.
func FirmwareMessage(version string, size int64, sum string) []byte {
	return fmt.Appendf(nil, "pcl-spool-station firmware v1\nversion=%s\nsize=%d\nsha256=%s\n", version, size, sum)
}

// ParseFirmwareKey reads the public key of the option firmware_public_key: a
// PEM block or the base64 of a DER SubjectPublicKeyInfo, of an ECDSA P-384
// key. An empty option is no key.
func ParseFirmwareKey(s string) (*ecdsa.PublicKey, error) {
	s = strings.TrimSpace(s)
	if s == "" {
		return nil, nil //nolint:nilnil // no key configured is not an error.
	}

	var der []byte

	if block, _ := pem.Decode([]byte(s)); block != nil {
		der = block.Bytes
	} else {
		raw, err := base64.StdEncoding.DecodeString(strings.Join(strings.Fields(s), ""))
		if err != nil {
			return nil, errors.New("firmware_public_key is neither PEM nor base64")
		}

		der = raw
	}

	pub, err := x509.ParsePKIXPublicKey(der)
	if err != nil {
		return nil, fmt.Errorf("firmware_public_key: %w", err)
	}

	key, ok := pub.(*ecdsa.PublicKey)
	if !ok || key.Curve != elliptic.P384() {
		return nil, errors.New("firmware_public_key must be an ECDSA P-384 key")
	}

	return key, nil
}

// FirmwareHeader is the header line of an upload.
type FirmwareHeader struct {
	Version   string `json:"version"`
	Size      int64  `json:"size"`
	SHA256    string `json:"sha256"`
	Signature string `json:"signature"`
}

// FirmwareImage is a checked image the extension keeps.
type FirmwareImage struct {
	FirmwareHeader

	By string    `json:"by"`
	At time.Time `json:"at"`
}

// FirmwareOffer is the image offered to one station.
type FirmwareOffer struct {
	Version string    `json:"version"`
	SHA256  string    `json:"sha256"`
	Size    int64     `json:"size"`
	By      string    `json:"by"`
	At      time.Time `json:"at"`
}

// FirmwareResult is what a station last reported of an update.
type FirmwareResult struct {
	Version string    `json:"version"`
	OK      bool      `json:"ok"`
	Reason  string    `json:"reason,omitempty"`
	At      time.Time `json:"at"`
}

// errFirmware is a refused upload, with the code the page shows.
type errFirmware struct {
	code, detail string
}

func (e errFirmware) Error() string { return e.detail }

func refusedImage(detail string) error {
	return errFirmware{CodeBadFirmware, detail}
}

// SetDataDir sets the module's data directory the operator granted, empty
// for none.
func (s *Service) SetDataDir(dir string) {
	s.mu.Lock()
	s.dataDir = dir
	s.mu.Unlock()
}

func (s *Service) firmwareDir() string {
	s.mu.Lock()
	defer s.mu.Unlock()

	if s.dataDir == "" {
		return ""
	}

	return filepath.Join(s.dataDir, "firmware")
}

func (s *Service) firmwareKey() *ecdsa.PublicKey {
	s.mu.Lock()
	defer s.mu.Unlock()

	return s.fwKey
}

// pageUploadFirmware takes a signed image for a station and offers it.
// Only the person who paired the station may.
func (s *Service) pageUploadFirmware(w http.ResponseWriter, r *http.Request) {
	id := r.PathValue("id")
	by := routesapi.PrincipalOf(r)

	if !s.isPairer(w, r, id, by) {
		return
	}

	dir := s.firmwareDir()
	staged := routesapi.BodyFileOf(r)

	if dir == "" || staged == "" {
		problem(w, http.StatusServiceUnavailable, CodeFirmwareUnavailable, "Firmware uploads are not set up",
			"Grant the extension its data directory and the upload route (Settings, Extensions, Spool Station).", nil)

		return
	}

	key := s.firmwareKey()
	if key == nil {
		problem(w, http.StatusServiceUnavailable, CodeFirmwareKeyMissing, "No firmware key is configured",
			"Set the option firmware_public_key to the public key the images are signed with.", nil)

		return
	}

	s.mu.Lock()
	base := s.dataDir
	s.mu.Unlock()

	img, err := s.keepImage(r.Context(), filepath.Join(base, filepath.FromSlash(staged)), dir, key, by)
	if err != nil {
		var refused errFirmware
		if errors.As(err, &refused) {
			problem(w, http.StatusBadRequest, refused.code, "The firmware image was refused", refused.detail, nil)

			return
		}

		storeFailed(w, "The firmware image could not be kept")

		return
	}

	offer := FirmwareOffer{Version: img.Version, SHA256: img.SHA256, Size: img.Size, By: by, At: img.At}
	if err := s.putJSON(r.Context(), "fwoffer/"+id, offer); err != nil {
		storeFailed(w, "The firmware offer could not be stored")

		return
	}

	_ = s.store.Delete(r.Context(), "fwresult/"+id)
	s.pruneImages(r.Context(), dir)

	answer(w, http.StatusOK, map[string]any{"offer": offer})
}

// pageWithdrawFirmware takes the offer back.
func (s *Service) pageWithdrawFirmware(w http.ResponseWriter, r *http.Request) {
	id := r.PathValue("id")

	if !s.isPairer(w, r, id, routesapi.PrincipalOf(r)) {
		return
	}

	if err := s.store.Delete(r.Context(), "fwoffer/"+id); err != nil && !errors.Is(err, ErrNoRecord) {
		storeFailed(w, "The firmware offer could not be removed")

		return
	}

	if dir := s.firmwareDir(); dir != "" {
		s.pruneImages(r.Context(), dir)
	}

	w.WriteHeader(http.StatusNoContent)
}

// isPairer answers a request about a station's firmware that does not come
// from the person who paired it.
func (s *Service) isPairer(w http.ResponseWriter, r *http.Request, id, by string) bool {
	if !validStation(id) {
		badRequest(w, "station must be st_ and 12 hex digits")

		return false
	}

	p, ok, err := s.pairing(r.Context(), id)
	if err != nil {
		pairingFailed(w)

		return false
	}

	if !ok {
		problem(w, http.StatusNotFound, CodeNoPairing, "The station is not paired", id, nil)

		return false
	}

	if by == "" || p.PairedBy != by {
		problem(w, http.StatusForbidden, CodeNotYourPairing,
			"Only the person who paired the station can update its firmware", "", nil)

		return false
	}

	return true
}

// keepImage reads a staged upload, checks it and keeps the image under its
// SHA-256. It returns the kept image.
func (s *Service) keepImage(ctx context.Context, staged, dir string, key *ecdsa.PublicKey, by string) (FirmwareImage, error) {
	f, err := os.Open(staged) //nolint:gosec // the host's staged file under our data directory.
	if err != nil {
		return FirmwareImage{}, err
	}
	defer f.Close()

	br := bufio.NewReaderSize(f, maxHeaderBytes+len(firmwareMagic))

	magic := make([]byte, len(firmwareMagic))
	if _, err := io.ReadFull(br, magic); err != nil || string(magic) != firmwareMagic {
		return FirmwareImage{}, refusedImage("not a signed station firmware (made with tools/sign_firmware.py)")
	}

	line, err := br.ReadSlice('\n')
	if err != nil || len(line) > maxHeaderBytes {
		return FirmwareImage{}, refusedImage("the header line is missing or too long")
	}

	var h FirmwareHeader
	if err := json.Unmarshal(line, &h); err != nil {
		return FirmwareImage{}, refusedImage("the header is not JSON")
	}

	if err := checkHeader(h, key); err != nil {
		return FirmwareImage{}, err
	}

	if err := os.MkdirAll(dir, 0o700); err != nil {
		return FirmwareImage{}, err
	}

	tmp, err := os.CreateTemp(dir, "upload-*")
	if err != nil {
		return FirmwareImage{}, err
	}

	keep := false
	defer func() {
		if !keep {
			_ = os.Remove(tmp.Name())
		}
	}()

	sum := sha256.New()

	n, err := io.Copy(io.MultiWriter(tmp, sum), io.LimitReader(br, maxFirmwareBytes+1))
	if cerr := tmp.Close(); err == nil {
		err = cerr
	}

	if err != nil {
		return FirmwareImage{}, err
	}

	if n != h.Size {
		return FirmwareImage{}, refusedImage(fmt.Sprintf("the image has %d bytes, the header says %d", n, h.Size))
	}

	if hex.EncodeToString(sum.Sum(nil)) != h.SHA256 {
		return FirmwareImage{}, refusedImage("the SHA-256 of the image does not match the header")
	}

	if err := checkESPImage(tmp.Name()); err != nil {
		return FirmwareImage{}, err
	}

	if err := os.Rename(tmp.Name(), filepath.Join(dir, h.SHA256+".bin")); err != nil {
		return FirmwareImage{}, err
	}

	keep = true

	img := FirmwareImage{FirmwareHeader: h, By: by, At: s.now().UTC()}
	if err := s.putJSON(ctx, "fw/"+h.SHA256, img); err != nil {
		return FirmwareImage{}, err
	}

	return img, nil
}

// checkHeader checks the header's fields and its signature.
func checkHeader(h FirmwareHeader, key *ecdsa.PublicKey) error {
	if !versionPattern.MatchString(h.Version) {
		return refusedImage("the version must be three numbers, such as 0.2.2")
	}

	if h.Size < 1 || h.Size > maxFirmwareBytes {
		return refusedImage("the image must be 1 byte to 4 MiB, one app slot")
	}

	if raw, err := hex.DecodeString(h.SHA256); err != nil || len(raw) != sha256.Size || h.SHA256 != strings.ToLower(h.SHA256) {
		return refusedImage("sha256 must be 64 lowercase hex digits")
	}

	sig, err := base64.StdEncoding.DecodeString(h.Signature)
	if err != nil || len(sig) > 104 { // DER of two 384-bit integers
		return refusedImage("the signature is not base64 of an ECDSA signature")
	}

	digest := sha512.Sum384(FirmwareMessage(h.Version, h.Size, h.SHA256))
	if !ecdsa.VerifyASN1(key, digest[:], sig) {
		return refusedImage("the signature does not match the configured firmware key")
	}

	return nil
}

// checkESPImage refuses a file that does not start like an ESP32 app image.
func checkESPImage(path string) error {
	f, err := os.Open(path) //nolint:gosec // our own file.
	if err != nil {
		return err
	}
	defer f.Close()

	first := make([]byte, 1)
	if _, err := io.ReadFull(f, first); err != nil || first[0] != espImageMagic {
		return refusedImage("the image is not an ESP32 app image")
	}

	return nil
}

// pruneImages removes kept images no station is offered any more, and the
// oldest ones beyond maxFirmwareImages.
func (s *Service) pruneImages(ctx context.Context, dir string) {
	offered := map[string]bool{}

	keys, _ := s.store.List(ctx, "fwoffer/")
	for _, k := range keys {
		var o FirmwareOffer
		if raw, err := s.store.Get(ctx, k); err == nil && json.Unmarshal(raw, &o) == nil {
			offered[o.SHA256] = true
		}
	}

	images, _ := s.store.List(ctx, "fw/")
	for _, k := range images {
		sum := strings.TrimPrefix(k, "fw/")
		if offered[sum] {
			continue
		}

		_ = os.Remove(filepath.Join(dir, sum+".bin"))
		_ = s.store.Delete(ctx, k)
	}
}

func (s *Service) offerOf(ctx context.Context, id string) (FirmwareOffer, bool) {
	raw, err := s.store.Get(ctx, "fwoffer/"+id)
	if err != nil {
		return FirmwareOffer{}, false
	}

	var o FirmwareOffer
	if json.Unmarshal(raw, &o) != nil {
		return FirmwareOffer{}, false
	}

	return o, true
}

// offerFor is the offer the state answer carries for a station: the image
// with its signature, unless the station runs that version already.
func (s *Service) offerFor(ctx context.Context, id, running string) map[string]any {
	o, ok := s.offerOf(ctx, id)
	if !ok || o.Version == running {
		return nil
	}

	raw, err := s.store.Get(ctx, "fw/"+o.SHA256)
	if err != nil {
		return nil
	}

	var img FirmwareImage
	if json.Unmarshal(raw, &img) != nil {
		return nil
	}

	return map[string]any{"version": img.Version, "size": img.Size, "sha256": img.SHA256, "signature": img.Signature}
}

type chunkIn struct {
	Station string `json:"station"`
	Key     string `json:"key"`
	SHA256  string `json:"sha256"`
	Offset  int64  `json:"offset"`
}

// deviceFirmwareChunk answers up to 256 KiB of the image offered to the
// station, as application/octet-stream. Only the offered image, only to the
// station it is offered to.
func (s *Service) deviceFirmwareChunk(w http.ResponseWriter, r *http.Request) {
	var in chunkIn
	if !decode(w, r, &in) {
		return
	}

	if !s.authStation(w, r, in.Station, in.Key) {
		return
	}

	o, ok := s.offerOf(r.Context(), in.Station)
	dir := s.firmwareDir()

	if !ok || o.SHA256 != in.SHA256 || dir == "" {
		problem(w, http.StatusNotFound, CodeNoFirmwareOffer, "No such firmware is offered to this station", "", nil)

		return
	}

	if in.Offset < 0 || in.Offset >= o.Size {
		badRequest(w, "offset outside the image")

		return
	}

	f, err := os.Open(filepath.Join(dir, o.SHA256+".bin"))
	if err != nil {
		problem(w, http.StatusNotFound, CodeNoFirmwareOffer, "The offered image is gone; upload it again", "", nil)

		return
	}
	defer f.Close()

	n := min(int64(firmwareChunk), o.Size-in.Offset)
	buf := make([]byte, n)

	if _, err := f.ReadAt(buf, in.Offset); err != nil {
		problem(w, http.StatusNotFound, CodeNoFirmwareOffer, "The offered image could not be read", "", nil)

		return
	}

	w.Header().Set("Content-Type", "application/octet-stream")
	w.WriteHeader(http.StatusOK)
	_, _ = io.Copy(w, bytes.NewReader(buf))
}

type resultIn struct {
	Station string `json:"station"`
	Key     string `json:"key"`
	Version string `json:"version"`
	OK      bool   `json:"ok"`
	Reason  string `json:"reason"`
}

// deviceFirmwareResult keeps what a station reports of an update. A station
// running the offered version has nothing left to do, so the offer goes.
func (s *Service) deviceFirmwareResult(w http.ResponseWriter, r *http.Request) {
	var in resultIn
	if !decode(w, r, &in) {
		return
	}

	if !s.authStation(w, r, in.Station, in.Key) {
		return
	}

	if !versionPattern.MatchString(in.Version) {
		badRequest(w, "version must be three numbers")

		return
	}

	res := FirmwareResult{Version: in.Version, OK: in.OK, Reason: cleanReason(in.Reason), At: s.now().UTC()}
	if err := s.putJSON(r.Context(), "fwresult/"+in.Station, res); err != nil {
		storeFailed(w, "The firmware result could not be stored")

		return
	}

	if o, ok := s.offerOf(r.Context(), in.Station); ok && in.OK && o.Version == in.Version {
		_ = s.store.Delete(r.Context(), "fwoffer/"+in.Station)

		if dir := s.firmwareDir(); dir != "" {
			s.pruneImages(r.Context(), dir)
		}
	}

	answer(w, http.StatusOK, map[string]any{"result": res})
}

// cleanReason keeps a short, printable reason.
func cleanReason(s string) string {
	s = strings.Map(func(r rune) rune {
		if unicode.IsControl(r) {
			return ' '
		}

		return r
	}, strings.TrimSpace(s))

	if runes := []rune(s); len(runes) > maxReasonRunes {
		s = string(runes[:maxReasonRunes])
	}

	return s
}

// firmwareView is what the page shows of a station's firmware.
type firmwareView struct {
	Offer  *FirmwareOffer  `json:"offer,omitempty"`
	Result *FirmwareResult `json:"result,omitempty"`
}

func (s *Service) firmwareViewOf(ctx context.Context, id string) *firmwareView {
	v := firmwareView{}

	if o, ok := s.offerOf(ctx, id); ok {
		v.Offer = &o
	}

	if raw, err := s.store.Get(ctx, "fwresult/"+id); err == nil {
		var res FirmwareResult
		if json.Unmarshal(raw, &res) == nil {
			v.Result = &res
		}
	}

	if v.Offer == nil && v.Result == nil {
		return nil
	}

	return &v
}
