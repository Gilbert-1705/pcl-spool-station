package opt

import (
	"bytes"
	"encoding/hex"
	"errors"
	"math"
	"os"
	"strings"
	"testing"
)

func TestUUIDDerivationMatchesTheSpecification(t *testing.T) {
	// Values from §3.2.1 of the specification and the RFC 4122 algorithm.
	brand := BrandUUID("Prusament")
	if got, want := brand.String(), "ae5ff34e-298e-50c9-8f77-92a97fb30b09"; got != want {
		t.Fatalf("brand_uuid = %s, want %s", got, want)
	}

	if got, want := MaterialUUID(brand, "PLA Prusa Galaxy Black").String(), "1aaca54a-431f-5601-adf5-85dd018f487f"; got != want {
		t.Errorf("material_uuid = %s, want %s", got, want)
	}

	if got, want := PackageUUID(brand, 1234).String(), "7ed3ce83-764d-56de-bdcd-dc5226a0efd1"; got != want {
		t.Errorf("package_uuid = %s, want %s", got, want)
	}

	uid, _ := hex.DecodeString("E0040108662F6FBC")
	if got, want := InstanceUUID(uid).String(), "bf63e92d-9ca5-53d7-9fab-ffdd0240c585"; got != want {
		t.Errorf("instance_uuid = %s, want %s", got, want)
	}
}

func TestParseUUID(t *testing.T) {
	u, err := ParseUUID("AE5FF34E298E50C98F7792A97FB30B09")
	if err != nil || u.String() != "ae5ff34e-298e-50c9-8f77-92a97fb30b09" {
		t.Fatalf("ParseUUID = %v, %v", u, err)
	}

	if _, err := ParseUUID("not-a-uuid"); !errors.Is(err, ErrUUID) {
		t.Errorf("err = %v, want ErrUUID", err)
	}
}

func TestCBORRoundTrip(t *testing.T) {
	var e Encoder

	e.MapHeader(7)
	e.Int(0)
	e.Int(-500)
	e.Int(1)
	e.Text("Prusament")
	e.Int(2)
	e.Bytes([]byte{1, 2, 3})
	e.Int(3)
	e.Number(1.24)
	e.Int(4)
	e.Number(1000)
	e.Int(5)
	e.ArrayHeader(2)
	e.Int(17)
	e.Int(70000)
	e.Int(6)
	e.Int(1 << 40)

	it, n, err := Decode(append(e.Buf, 0, 0, 0)) // padding after the item
	if err != nil {
		t.Fatal(err)
	}

	if n != len(e.Buf) {
		t.Errorf("consumed %d, want %d", n, len(e.Buf))
	}

	if v, _ := it.Get(0); v.Kind != KindNeg {
		t.Errorf("key 0 kind %v", v.Kind)
	} else if i, _ := v.Int(); i != -500 {
		t.Errorf("key 0 = %d", i)
	}

	if v, _ := it.Get(1); v.Text != "Prusament" {
		t.Errorf("key 1 = %q", v.Text)
	}

	if v, _ := it.Get(3); math.Abs(v.Float-1.24) > 1e-6 {
		t.Errorf("key 3 = %v", v.Float)
	}

	if v, _ := it.Get(4); v.Kind != KindUint || v.Uint != 1000 {
		t.Errorf("key 4 = %+v, a whole number is an integer", v)
	}

	var again Encoder

	again.Item(it)

	if !bytes.Equal(again.Buf, e.Buf) {
		t.Errorf("re-encoded\n%x\nwant\n%x", again.Buf, e.Buf)
	}
}

func TestCBORIndefiniteAndHalf(t *testing.T) {
	// {_ 1: 1.5 (half), 2: (_ "ab", "c")} followed by padding
	in := []byte{0xbf, 0x01, 0xf9, 0x3e, 0x00, 0x02, 0x7f, 0x62, 'a', 'b', 0x61, 'c', 0xff, 0xff, 0x00}

	it, n, err := Decode(in)
	if err != nil {
		t.Fatal(err)
	}

	if n != len(in)-1 {
		t.Errorf("consumed %d", n)
	}

	if v, _ := it.Get(1); v.Float != 1.5 {
		t.Errorf("half = %v", v.Float)
	}

	if v, _ := it.Get(2); v.Text != "abc" {
		t.Errorf("chunks = %q", v.Text)
	}
}

func TestCBORRejectsMalformed(t *testing.T) {
	for _, in := range [][]byte{
		{},
		{0x5a, 0, 0, 0, 9, 1},          // byte string longer than the input
		{0xff},                         // a stray break
		{0x1c},                         // reserved additional information
		{0xa1, 0x01},                   // a map missing its value
		bytes.Repeat([]byte{0x81}, 40), // nested too deep
	} {
		if _, _, err := Decode(in); !errors.Is(err, ErrCBOR) {
			t.Errorf("Decode(%x) err = %v, want ErrCBOR", in, err)
		}
	}
}

func sampleMaterial() Material {
	brand := BrandUUID("Prusament")

	return Material{
		InstanceUUID:      MustParseUUID("3b0b6a52-6f3c-4c55-9c2e-61a8d1e3f7aa"),
		MaterialUUID:      MaterialUUID(brand, "PLA Prusa Galaxy Black"),
		BrandUUID:         brand,
		Class:             "FFF",
		Type:              "PLA",
		Name:              "PLA Prusa Galaxy Black",
		Brand:             "Prusament",
		NominalNetWeightG: 1000,
		EmptyContainerG:   193,
		ColorRGBA:         []byte{0x3d, 0x3e, 0x3d},
		Density:           1.24,
		MinPrintTemp:      205,
		MaxPrintTemp:      225,
		Tags:              []string{"glitter"},
	}
}

func TestBuildAndParseSLIX2(t *testing.T) {
	main, err := EncodeMain(sampleMaterial())
	if err != nil {
		t.Fatal(err)
	}

	mem, layout, err := Build(320, main, DefaultAuxSize)
	if err != nil {
		t.Fatal(err)
	}

	if len(mem) != 320 {
		t.Fatalf("len %d", len(mem))
	}

	if !bytes.Equal(mem[:4], []byte{0xe1, 0x40, 40, 0x01}) {
		t.Errorf("CC %x", mem[:4])
	}

	if layout.Aux.Start%BlockSize != 0 || layout.Aux.Len() < DefaultAuxSize {
		t.Errorf("aux region %+v not block aligned or too small", layout.Aux)
	}

	if mem[layout.Payload.End] != 0xfe || layout.Payload.End != 319 {
		t.Errorf("terminator at %d", layout.Payload.End)
	}

	p, err := Parse(mem)
	if err != nil {
		t.Fatal(err)
	}

	if p.Format != FormatOpenPrintTag || !p.HasAux || p.Layout.Aux != layout.Aux || p.Layout.Main.Start != layout.Main.Start {
		t.Fatalf("parsed %+v\nbuilt %+v", p.Layout, layout)
	}

	got := DecodeMain(p.Main, nil)
	want := sampleMaterial()

	if got.Name != want.Name || got.Brand != want.Brand || got.Type != "PLA" || got.InstanceUUID != want.InstanceUUID ||
		got.MaterialUUID != want.MaterialUUID || got.ColorHex() != "#3D3E3DFF" || got.Density != 1.24 ||
		got.EmptyContainerG != 193 || got.MaxPrintTemp != 225 || len(got.Tags) != 1 || got.Tags[0] != "glitter" {
		t.Errorf("decoded %+v", got)
	}

	// The derivable UUIDs are not on the tag.
	if _, ok := p.Main.Get(KeyMaterialUUID); ok {
		t.Error("material_uuid written although derivable")
	}

	if _, ok := p.Main.Get(KeyBrandUUID); ok {
		t.Error("brand_uuid written although derivable")
	}
}

// An ICODE SLIX2 has 316 bytes of user data; its block 79 is a counter.
// The layout keeps to the 312 bytes the capability container can state,
// like the specification's sample, and leaves the last block alone.
func TestBuildForTheUserMemoryOfAnSLIX2(t *testing.T) {
	main, err := EncodeMain(sampleMaterial())
	if err != nil {
		t.Fatal(err)
	}

	mem, layout, err := Build(316, main, DefaultAuxSize)
	if err != nil {
		t.Fatal(err)
	}

	if len(mem) != 316 || !bytes.Equal(mem[:4], []byte{0xe1, 0x40, 39, 0x01}) {
		t.Fatalf("len %d, CC %x", len(mem), mem[:4])
	}

	if layout.Payload.End != 311 || mem[311] != 0xfe {
		t.Errorf("terminator at %d", layout.Payload.End)
	}

	if !bytes.Equal(mem[312:], make([]byte, 4)) {
		t.Errorf("last block %x, want it empty", mem[312:])
	}

	if p, err := Parse(mem); err != nil || p.Format != FormatOpenPrintTag || !p.HasAux {
		t.Fatalf("parsed %+v, %v", p, err)
	}
}

func TestBuildRefusesWhatDoesNotFit(t *testing.T) {
	m := sampleMaterial()
	m.Name = strings.Repeat("x", 63)

	main, err := EncodeMain(m)
	if err != nil {
		t.Fatal(err)
	}

	if _, _, err := Build(64, main, DefaultAuxSize); !errors.Is(err, ErrTooSmall) {
		t.Errorf("err = %v, want ErrTooSmall", err)
	}
}

func TestParseTheSpecificationSample(t *testing.T) {
	dump, err := os.ReadFile("testdata/openprinttag_sample_01.hex")
	if err != nil {
		t.Fatal(err)
	}

	mem, err := hex.DecodeString(strings.ReplaceAll(string(dump), "\n", ""))
	if err != nil || len(mem) != 312 {
		t.Fatalf("fixture: %d bytes, %v", len(mem), err)
	}

	p, err := Parse(mem)
	if err != nil {
		t.Fatal(err)
	}

	if p.Format != FormatOpenPrintTag || p.Records != 2 {
		t.Fatalf("format %s records %d", p.Format, p.Records)
	}

	// Offsets from 01_info.yaml of the specification.
	if p.Layout.Meta.Start != 66 || p.Layout.Main.Start != 70 || p.Layout.Main.Len() != 206 {
		t.Errorf("layout %+v", p.Layout)
	}

	uid, _ := hex.DecodeString("E0040108662F6FBC")
	m := DecodeMain(p.Main, uid)

	if m.Name != "PLA Prusa Galaxy Black" || m.Brand != "Prusament" || m.Type != "PLA" || m.Class != "FFF" {
		t.Errorf("material %+v", m)
	}

	if m.ColorHex() != "#3D3E3DFF" || m.NominalNetWeightG != 1000 || m.ActualNetWeightG != 1012 || m.EmptyContainerG != 280 {
		t.Errorf("numbers %+v", m)
	}

	if m.MaterialUUID.String() != "1aaca54a-431f-5601-adf5-85dd018f487f" {
		t.Errorf("material_uuid %s", m.MaterialUUID)
	}

	if m.InstanceUUID != InstanceUUID(uid) {
		t.Errorf("instance_uuid %s not derived from the UID", m.InstanceUUID)
	}

	if !p.HasAux {
		t.Error("aux region not found")
	}
}

func TestParseBlankAndForeign(t *testing.T) {
	if p, err := Parse(make([]byte, 320)); err != nil || p.Format != FormatBlank {
		t.Errorf("zeros: %v %v", p.Format, err)
	}

	empty := make([]byte, 320)
	copy(empty, []byte{0xe1, 0x40, 40, 0x01, 0x03, 0x00, 0xfe})

	if p, err := Parse(empty); err != nil || p.Format != FormatBlank {
		t.Errorf("empty NDEF: %v %v", p.Format, err)
	}

	// One URI record, "https://a.b".
	uri := []byte{0xe1, 0x40, 40, 0x01, 0x03, 0x08, 0xd1, 0x01, 0x04, 'U', 0x04, 'a', '.', 'b', 0xfe}
	foreign := make([]byte, 320)
	copy(foreign, uri)

	if p, err := Parse(foreign); err != nil || p.Format != FormatForeign {
		t.Errorf("URI only: %v %v", p.Format, err)
	}
}

func TestEncodeMainTruncatesToTheSpecLimits(t *testing.T) {
	m := sampleMaterial()
	m.Brand = strings.Repeat("ä", 20) // 40 bytes, limit 31

	main, err := EncodeMain(m)
	if err != nil {
		t.Fatal(err)
	}

	it, _, err := Decode(main)
	if err != nil {
		t.Fatal(err)
	}

	v, _ := it.Get(KeyBrandName)
	if len(v.Text) > 31 || !strings.HasPrefix(strings.Repeat("ä", 20), v.Text) {
		t.Errorf("brand %q (%d bytes)", v.Text, len(v.Text))
	}
}

func TestColor(t *testing.T) {
	if got := ParseColor("#3D3E3DFF"); !bytes.Equal(got, []byte{0x3d, 0x3e, 0x3d}) {
		t.Errorf("opaque %x", got)
	}

	if got := ParseColor("#3D3E3D80"); len(got) != 4 {
		t.Errorf("alpha %x", got)
	}

	if ParseColor("red") != nil {
		t.Error("named colour accepted")
	}
}
