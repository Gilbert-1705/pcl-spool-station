package station

import (
	"bytes"
	"context"
	"crypto/ecdsa"
	"crypto/elliptic"
	"crypto/rand"
	"crypto/sha256"
	"crypto/sha512"
	"crypto/x509"
	"encoding/base64"
	"encoding/hex"
	"encoding/json"
	"fmt"
	"io"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"testing"

	"github.com/prusa3d/prusa-connect/sdk/routesapi"
)

// signedImage makes an upload as tools/sign_firmware.py does.
func signedImage(t *testing.T, key *ecdsa.PrivateKey, version string, image []byte) []byte {
	t.Helper()

	sum := sha256.Sum256(image)
	h := FirmwareHeader{Version: version, Size: int64(len(image)), SHA256: hex.EncodeToString(sum[:])}
	digest := sha512.Sum384(FirmwareMessage(h.Version, h.Size, h.SHA256))

	sig, err := ecdsa.SignASN1(rand.Reader, key, digest[:])
	if err != nil {
		t.Fatal(err)
	}

	h.Signature = base64.StdEncoding.EncodeToString(sig)
	line, _ := json.Marshal(h)

	return append(append([]byte(firmwareMagic), append(line, '\n')...), image...)
}

func fakeImage(n int) []byte {
	b := bytes.Repeat([]byte{0x5a}, n)
	b[0] = espImageMagic

	return b
}

type fwRig struct {
	*rig
	data string
	key  *ecdsa.PrivateKey
}

func newFwRig(t *testing.T) *fwRig {
	t.Helper()

	r := newRig(t)
	key, _ := ecdsa.GenerateKey(elliptic.P384(), rand.Reader)
	der, _ := x509.MarshalPKIXPublicKey(&key.PublicKey)

	set := DefaultSettings()
	set.FirmwarePublicKey = base64.StdEncoding.EncodeToString(der)
	r.svc.Configure(set)

	data := t.TempDir()
	r.svc.SetDataDir(data)

	// The station has said hello with firmware 0.2.1.
	r.do("POST", "/device/v1/hello", map[string]any{"station": st, "firmware": "0.2.1"})

	return &fwRig{rig: r, data: data, key: key}
}

// upload stages body as the host does and calls the upload route as who.
func (f *fwRig) upload(who string, body []byte) (int, map[string]any) {
	f.t.Helper()

	name := "staged/T" + fmt.Sprint(len(body))
	_ = os.MkdirAll(filepath.Join(f.data, "staged"), 0o700)

	if err := os.WriteFile(filepath.Join(f.data, name), body, 0o600); err != nil {
		f.t.Fatal(err)
	}

	req := httptest.NewRequest("PUT", "/stations/"+st+"/firmware", nil)

	inner, err := routesapi.Request{Method: "PUT", Path: "/", Principal: who, BodyFile: name}.HTTP(context.Background())
	if err != nil {
		f.t.Fatal(err)
	}

	rec := httptest.NewRecorder()
	f.h.ServeHTTP(rec, req.WithContext(inner.Context()))

	out := map[string]any{}
	_ = json.Unmarshal(rec.Body.Bytes(), &out)

	return rec.Code, out
}

func (f *fwRig) chunk(sum string, offset int64) (int, []byte) {
	f.t.Helper()

	b, _ := json.Marshal(map[string]any{"station": st, "key": testKey, "sha256": sum, "offset": offset})
	req := asPerson(f.t, httptest.NewRequest("POST", "/device/v1/firmware/chunk", bytes.NewReader(b)))
	req.Header.Set("Content-Type", "application/json")

	rec := httptest.NewRecorder()
	f.h.ServeHTTP(rec, req)
	body, _ := io.ReadAll(rec.Body)

	return rec.Code, body
}

func TestFirmwareIsOfferedFetchedAndFinished(t *testing.T) {
	f := newFwRig(t)
	image := fakeImage(600 << 10)
	sum := sha256.Sum256(image)
	hexSum := hex.EncodeToString(sum[:])

	code, out := f.upload("user:test", signedImage(t, f.key, "0.2.2", image))
	if code != 200 || out["offer"].(map[string]any)["version"] != "0.2.2" {
		t.Fatalf("upload %d %v", code, out)
	}

	if _, err := os.Stat(filepath.Join(f.data, "firmware", hexSum+".bin")); err != nil {
		t.Fatalf("image not kept: %v", err)
	}

	// The state answer carries the offer with its signature.
	_, state := f.do("POST", "/device/v1/state", map[string]any{"station": st, "gross_g": 0})
	fw, ok := state["firmware"].(map[string]any)
	if !ok || fw["sha256"] != hexSum || fw["signature"] == "" || fw["size"] != float64(len(image)) {
		t.Fatalf("state %v", state)
	}

	// The image in chunks of 256 KiB.
	var got []byte

	for off := int64(0); off < int64(len(image)); {
		code, b := f.chunk(hexSum, off)
		if code != 200 || len(b) == 0 || len(b) > firmwareChunk {
			t.Fatalf("chunk at %d: %d, %d bytes", off, code, len(b))
		}

		got = append(got, b...)
		off += int64(len(b))
	}

	if !bytes.Equal(got, image) {
		t.Fatal("chunks do not add up to the image")
	}

	if code, _ := f.chunk(hexSum, int64(len(image))); code != 400 {
		t.Errorf("past the end: %d", code)
	}

	if code, _ := f.chunk(hex.EncodeToString(make([]byte, 32)), 0); code != 404 {
		t.Errorf("another image: %d", code)
	}

	// The station runs it: the offer and the image go.
	code, _ = f.do("POST", "/device/v1/firmware/result", map[string]any{"station": st, "version": "0.2.2", "ok": true})
	if code != 200 {
		t.Fatalf("result %d", code)
	}

	_, state = f.do("POST", "/device/v1/state", map[string]any{"station": st, "gross_g": 0})
	if state["firmware"] != nil {
		t.Errorf("still offered: %v", state["firmware"])
	}

	if _, err := os.Stat(filepath.Join(f.data, "firmware", hexSum+".bin")); !os.IsNotExist(err) {
		t.Errorf("image kept after the update: %v", err)
	}

	_, page := f.do("GET", "/stations", nil)
	st0 := page["stations"].([]any)[0].(map[string]any)
	if st0["firmware"] != "0.2.1" {
		t.Errorf("version shadowed: %v", st0["firmware"])
	}

	view := st0["update"].(map[string]any)
	if view["result"].(map[string]any)["ok"] != true || view["offer"] != nil {
		t.Errorf("page %v", view)
	}
}

func TestFirmwareTheStationRunsIsNotOffered(t *testing.T) {
	f := newFwRig(t)

	if code, out := f.upload("user:test", signedImage(t, f.key, "0.2.1", fakeImage(4096))); code != 200 {
		t.Fatalf("upload %d %v", code, out)
	}

	_, state := f.do("POST", "/device/v1/state", map[string]any{"station": st, "gross_g": 0})
	if state["firmware"] != nil {
		t.Errorf("offered the running version: %v", state["firmware"])
	}
}

func TestFirmwareUploadsAreChecked(t *testing.T) {
	f := newFwRig(t)
	other, _ := ecdsa.GenerateKey(elliptic.P384(), rand.Reader)
	good := signedImage(t, f.key, "0.2.2", fakeImage(4096))

	tampered := bytes.Clone(good)
	tampered[len(tampered)-1] ^= 1

	notESP := signedImage(t, f.key, "0.2.2", bytes.Repeat([]byte{1}, 4096))

	cases := []struct {
		name string
		who  string
		body []byte
		code int
		want string
	}{
		{"not the pairer", "user:else", good, 403, CodeNotYourPairing},
		{"nobody", "", good, 403, CodeNotYourPairing},
		{"another key", "user:test", signedImage(t, other, "0.2.2", fakeImage(4096)), 400, CodeBadFirmware},
		{"changed image", "user:test", tampered, 400, CodeBadFirmware},
		{"not an app image", "user:test", notESP, 400, CodeBadFirmware},
		{"bad version", "user:test", signedImage(t, f.key, "v1", fakeImage(4096)), 400, CodeBadFirmware},
		{"no header", "user:test", fakeImage(4096), 400, CodeBadFirmware},
		{"too big", "user:test", signedImage(t, f.key, "0.2.2", fakeImage(maxFirmwareBytes+1)), 400, CodeBadFirmware},
	}

	for _, c := range cases {
		if code, out := f.upload(c.who, c.body); code != c.code || out["code"] != c.want {
			t.Errorf("%s: %d %v", c.name, code, out["code"])
		}
	}

	entries, _ := os.ReadDir(filepath.Join(f.data, "firmware"))
	if len(entries) != 0 {
		t.Errorf("refused uploads left %d files", len(entries))
	}
}

func TestFirmwareNeedsADataDirectoryAndAKey(t *testing.T) {
	f := newFwRig(t)
	body := signedImage(t, f.key, "0.2.2", fakeImage(4096))

	f.svc.Configure(DefaultSettings()) // no key

	if code, out := f.upload("user:test", body); code != 503 || out["code"] != CodeFirmwareKeyMissing {
		t.Errorf("no key: %d %v", code, out)
	}

	f.svc.SetDataDir("")

	if code, out := f.upload("user:test", body); code != 503 || out["code"] != CodeFirmwareUnavailable {
		t.Errorf("no data directory: %d %v", code, out)
	}

	if _, err := ParseFirmwareKey("not a key"); err == nil {
		t.Error("a bad key was taken")
	}

	rsaLike := base64.StdEncoding.EncodeToString([]byte("abc"))
	if _, err := ParseFirmwareKey(rsaLike); err == nil {
		t.Error("garbage DER was taken")
	}
}

func TestFirmwareOfferIsWithdrawnByThePairerOnly(t *testing.T) {
	f := newFwRig(t)
	f.upload("user:test", signedImage(t, f.key, "0.2.2", fakeImage(4096)))

	req := httptest.NewRequest("DELETE", "/stations/"+st+"/firmware", nil)
	inner, _ := routesapi.Request{Method: "DELETE", Path: "/", Principal: "user:else"}.HTTP(context.Background())
	rec := httptest.NewRecorder()
	f.h.ServeHTTP(rec, req.WithContext(inner.Context()))

	if rec.Code != http.StatusForbidden {
		t.Errorf("someone else withdrew: %d", rec.Code)
	}

	if code, _ := f.do("DELETE", "/stations/"+st+"/firmware", nil); code != 204 {
		t.Errorf("withdraw %d", code)
	}

	entries, _ := os.ReadDir(filepath.Join(f.data, "firmware"))
	if len(entries) != 0 {
		t.Errorf("withdrawn image kept: %d files", len(entries))
	}
}
