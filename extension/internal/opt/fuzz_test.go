package opt

import (
	"encoding/hex"
	"os"
	"strings"
	"testing"
)

// The station sends what it read off a tag; a tag can hold anything. Parse
// and Decode must answer an error for memory they cannot read, never panic.

func fuzzSeeds(f *testing.F) {
	f.Helper()

	if dump, err := os.ReadFile("testdata/openprinttag_sample_01.hex"); err == nil {
		if mem, err := hex.DecodeString(strings.ReplaceAll(string(dump), "\n", "")); err == nil {
			f.Add(mem)
		}
	}

	if main, err := EncodeMain(sampleMaterial()); err == nil {
		if mem, _, err := Build(320, main, DefaultAuxSize); err == nil {
			f.Add(mem)
		}
	}

	f.Add([]byte{})
	f.Add([]byte{0xe1, 0x40, 40, 0x01, 0x03, 0x05, 0xd2, 0x00, 0x00, 0x00, 0xfe})
}

func FuzzParse(f *testing.F) {
	fuzzSeeds(f)
	f.Fuzz(func(_ *testing.T, mem []byte) {
		_, _ = Parse(mem)
	})
}

func FuzzDecode(f *testing.F) {
	fuzzSeeds(f)
	f.Add([]byte{0xbf, 0x01, 0x02, 0xff})
	f.Fuzz(func(_ *testing.T, b []byte) {
		_, _, _ = Decode(b)
	})
}

// tagWith wraps an OpenPrintTag payload in a capability container, an NDEF
// TLV and a short media-type record.
func tagWith(payload []byte) []byte {
	rec := append([]byte{0xd2, byte(len(MIMEType)), byte(len(payload))}, MIMEType...)
	rec = append(rec, payload...)
	mem := append([]byte{0xe1, 0x40, 0x20, 0x01, 0x03, byte(len(rec))}, rec...)

	return append(mem, 0xfe, 0, 0, 0)
}

// Two tags from the marketplace review that made Parse panic.
func TestParseDoesNotPanicOnCraftedTags(t *testing.T) {
	var meta Encoder
	meta.MapHeader(3)
	meta.Int(0) // main region at 7
	meta.Int(7)
	meta.Int(2) // aux region at 8
	meta.Int(8)
	meta.Int(3) // aux size -5
	meta.Int(-5)

	for name, mem := range map[string][]byte{
		// IL flag set, the id length byte lies past the memory.
		"id length past the memory": {0xe1, 0x40, 0x02, 0x01, 0x03, 0x03, 0x19, 0x01, 0x00},
		"negative aux size":         tagWith(append(meta.Buf, 0xa0, 0xa0, 0xa0, 0xa0, 0xa0)),
	} {
		func() {
			defer func() {
				if r := recover(); r != nil {
					t.Errorf("%s: panic %v", name, r)
				}
			}()

			if _, err := Parse(mem); err == nil && name == "id length past the memory" {
				t.Errorf("%s: no error", name)
			}
		}()
	}
}
