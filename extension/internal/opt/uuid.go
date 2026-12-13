package opt

import (
	"crypto/sha1" //nolint:gosec // UUIDv5 is defined over SHA-1 (RFC 4122 §4.3).
	"encoding/hex"
	"errors"
	"fmt"
	"strings"
)

// UUID is a 16-byte RFC 4122 UUID.
type UUID [16]byte

// The namespaces the OpenPrintTag specification derives UUIDs in (§3.2.1).
var (
	NamespaceBrand    = MustParseUUID("5269dfb7-1559-440a-85be-aba5f3eff2d2")
	NamespaceMaterial = MustParseUUID("616fc86d-7d99-4953-96c7-46d2836b9be9")
	NamespacePackage  = MustParseUUID("6f7d485e-db8d-4979-904e-a231cd6602b2")
	NamespaceInstance = MustParseUUID("31062f81-b5bd-4f86-a5f8-46367e841508")
)

// ErrUUID is returned for text that is not a UUID.
var ErrUUID = errors.New("opt: not a UUID")

// ParseUUID reads the canonical 8-4-4-4-12 form, or 32 hex digits.
func ParseUUID(s string) (UUID, error) {
	var u UUID

	h := strings.ReplaceAll(strings.TrimSpace(s), "-", "")
	if len(h) != 32 {
		return u, fmt.Errorf("%w: %q", ErrUUID, s)
	}

	if _, err := hex.Decode(u[:], []byte(h)); err != nil {
		return u, fmt.Errorf("%w: %q", ErrUUID, s)
	}

	return u, nil
}

// MustParseUUID is ParseUUID for constants.
func MustParseUUID(s string) UUID {
	u, err := ParseUUID(s)
	if err != nil {
		panic(err)
	}

	return u
}

// String is the canonical lowercase form.
func (u UUID) String() string {
	var b [36]byte

	hex.Encode(b[0:8], u[0:4])
	b[8] = '-'
	hex.Encode(b[9:13], u[4:6])
	b[13] = '-'
	hex.Encode(b[14:18], u[6:8])
	b[18] = '-'
	hex.Encode(b[19:23], u[8:10])
	b[23] = '-'
	hex.Encode(b[24:36], u[10:16])

	return string(b[:])
}

// IsZero reports whether u is the nil UUID.
func (u UUID) IsZero() bool { return u == UUID{} }

// V5 derives a name-based UUID (version 5) from a namespace and the binary
// concatenation of parts.
func V5(namespace UUID, parts ...[]byte) UUID {
	// SHA-1 is what RFC 9562 defines version 5 with; it names, it protects nothing.
	h := sha1.New() //nolint:gosec // nosemgrep: go.lang.security.audit.crypto.use_of_weak_crypto.use-of-sha1
	h.Write(namespace[:])

	for _, p := range parts {
		h.Write(p)
	}

	var u UUID

	copy(u[:], h.Sum(nil))
	u[6] = u[6]&0x0f | 0x50
	u[8] = u[8]&0x3f | 0x80

	return u
}

// BrandUUID derives brand_uuid from brand_name.
func BrandUUID(brandName string) UUID {
	return V5(NamespaceBrand, []byte(brandName))
}

// MaterialUUID derives material_uuid from brand_uuid and material_name.
func MaterialUUID(brand UUID, materialName string) UUID {
	return V5(NamespaceMaterial, brand[:], []byte(materialName))
}

// PackageUUID derives package_uuid from brand_uuid and the GTIN as a decimal
// string.
func PackageUUID(brand UUID, gtin uint64) UUID {
	return V5(NamespacePackage, brand[:], fmt.Appendf(nil, "%d", gtin))
}

// InstanceUUID derives instance_uuid from the 8-byte NFC-V tag UID, most
// significant byte (0xE0) first.
func InstanceUUID(uid []byte) UUID {
	return V5(NamespaceInstance, uid)
}
