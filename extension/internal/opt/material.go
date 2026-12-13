package opt

import (
	"encoding/hex"
	"fmt"
	"sort"
	"strings"
	"unicode/utf8"
)

// Keys of the main section this package writes or reads by name.
const (
	KeyInstanceUUID      = 0
	KeyPackageUUID       = 1
	KeyMaterialUUID      = 2
	KeyBrandUUID         = 3
	KeyGTIN              = 4
	KeyMaterialClass     = 8
	KeyMaterialType      = 9
	KeyMaterialName      = 10
	KeyBrandName         = 11
	KeyNominalNetWeight  = 16
	KeyActualNetWeight   = 17
	KeyEmptyContainer    = 18
	KeyPrimaryColor      = 19
	KeyTags              = 28
	KeyDensity           = 29
	KeyFilamentDiameter  = 30
	KeyMinPrintTemp      = 34
	KeyMaxPrintTemp      = 35
	KeyPreheatTemp       = 36
	KeyMinBedTemp        = 37
	KeyMaxBedTemp        = 38
	KeyMinChamberTemp    = 39
	KeyMaxChamberTemp    = 40
	KeyChamberTemp       = 41
	KeyMaterialAbbrev    = 52
	KeyDryingTemp        = 57
	KeyDryingTime        = 58
	KeyTransmissionDist  = 27
	KeyMaterialClassFFF  = 0
	KeyMaterialClassSLA  = 1
	maxSectionBytes      = 512
	maxMaterialNameBytes = 63
	maxBrandNameBytes    = 31
	maxAbbreviationBytes = 7
)

// Material is what a tag says about the material and this package (one
// spool). Zero values are left out of the main section.
type Material struct {
	InstanceUUID UUID // the Materials spool uuid
	MaterialUUID UUID
	PackageUUID  UUID
	BrandUUID    UUID

	Class        string // "FFF" or "SLA"
	Type         string // material_type abbreviation, such as "PLA"
	Name         string
	Abbreviation string
	Brand        string

	NominalNetWeightG  float64
	ActualNetWeightG   float64
	EmptyContainerG    float64
	ColorRGBA          []byte // 3 or 4 bytes
	Density            float64
	FilamentDiameterMM float64
	TransmissionDist   float64
	MinPrintTemp       int
	MaxPrintTemp       int
	PreheatTemp        int
	MinBedTemp         int
	MaxBedTemp         int
	MinChamberTemp     int
	MaxChamberTemp     int
	ChamberTemp        int
	DryingTemp         int
	DryingTimeMin      int
	Tags               []string // tag names from the tags enum
}

// MaterialTypeKey returns the enum key of a material type abbreviation, case
// insensitive.
func MaterialTypeKey(abbreviation string) (int64, bool) {
	for _, t := range MaterialTypes {
		if strings.EqualFold(t.Abbreviation, strings.TrimSpace(abbreviation)) {
			return t.Key, true
		}
	}

	return 0, false
}

// MaterialTypeName returns the abbreviation of a material type key.
func MaterialTypeName(key int64) (string, bool) {
	for _, t := range MaterialTypes {
		if t.Key == key {
			return t.Abbreviation, true
		}
	}

	return "", false
}

func tagKey(name string) (int64, bool) {
	for _, t := range MaterialTags {
		if t.Name == name {
			return t.Key, true
		}
	}

	return 0, false
}

func tagName(key int64) (string, bool) {
	for _, t := range MaterialTags {
		if t.Key == key {
			return t.Name, true
		}
	}

	return "", false
}

// truncate cuts s to at most n bytes without splitting a rune.
func truncate(s string, n int) string {
	if len(s) <= n {
		return s
	}

	for n > 0 && !utf8.RuneStart(s[n]) {
		n--
	}

	return s[:n]
}

// EncodeMain encodes the main section. A UUID equal to the one a reader
// derives from the other fields is left out to save space (§3.2.0.2).
func EncodeMain(m Material) ([]byte, error) {
	type entry struct {
		key   int64
		write func(*Encoder)
	}

	var entries []entry

	add := func(key int64, w func(*Encoder)) { entries = append(entries, entry{key, w}) }
	addUUID := func(key int64, u UUID) {
		if !u.IsZero() {
			add(key, func(e *Encoder) { e.Bytes(u[:]) })
		}
	}
	addInt := func(key int64, v int) {
		if v != 0 {
			add(key, func(e *Encoder) { e.Int(int64(v)) })
		}
	}
	addNum := func(key int64, v float64) {
		if v > 0 {
			add(key, func(e *Encoder) { e.Number(v) })
		}
	}
	addText := func(key int64, s string, max int) {
		if s = truncate(strings.TrimSpace(s), max); s != "" {
			add(key, func(e *Encoder) { e.Text(s) })
		}
	}

	name := truncate(strings.TrimSpace(m.Name), maxMaterialNameBytes)
	brand := truncate(strings.TrimSpace(m.Brand), maxBrandNameBytes)

	addUUID(KeyInstanceUUID, m.InstanceUUID)
	addUUID(KeyPackageUUID, m.PackageUUID)

	if brand == "" || m.MaterialUUID != MaterialUUID(BrandUUID(brand), name) {
		addUUID(KeyMaterialUUID, m.MaterialUUID)
	}

	if !(brand != "" && m.BrandUUID == BrandUUID(brand)) {
		addUUID(KeyBrandUUID, m.BrandUUID)
	}

	switch strings.ToUpper(m.Class) {
	case "SLA":
		add(KeyMaterialClass, func(e *Encoder) { e.Int(KeyMaterialClassSLA) })
	default:
		add(KeyMaterialClass, func(e *Encoder) { e.Int(KeyMaterialClassFFF) })
	}

	if k, ok := MaterialTypeKey(m.Type); ok {
		add(KeyMaterialType, func(e *Encoder) { e.Int(k) })
	}

	addText(KeyMaterialName, name, maxMaterialNameBytes)
	addText(KeyBrandName, brand, maxBrandNameBytes)
	addText(KeyMaterialAbbrev, m.Abbreviation, maxAbbreviationBytes)
	addNum(KeyNominalNetWeight, m.NominalNetWeightG)
	addNum(KeyActualNetWeight, m.ActualNetWeightG)
	addNum(KeyEmptyContainer, m.EmptyContainerG)

	if n := len(m.ColorRGBA); n == 3 || n == 4 {
		c := append([]byte(nil), m.ColorRGBA...)
		add(KeyPrimaryColor, func(e *Encoder) { e.Bytes(c) })
	}

	if len(m.Tags) > 0 {
		var keys []int64

		for _, t := range m.Tags {
			if k, ok := tagKey(t); ok {
				keys = append(keys, k)
			}
		}

		if len(keys) > 16 {
			keys = keys[:16]
		}

		if len(keys) > 0 {
			add(KeyTags, func(e *Encoder) {
				e.ArrayHeader(len(keys))

				for _, k := range keys {
					e.Int(k)
				}
			})
		}
	}

	addNum(KeyDensity, m.Density)
	addNum(KeyFilamentDiameter, m.FilamentDiameterMM)
	addNum(KeyTransmissionDist, m.TransmissionDist)
	addInt(KeyMinPrintTemp, m.MinPrintTemp)
	addInt(KeyMaxPrintTemp, m.MaxPrintTemp)
	addInt(KeyPreheatTemp, m.PreheatTemp)
	addInt(KeyMinBedTemp, m.MinBedTemp)
	addInt(KeyMaxBedTemp, m.MaxBedTemp)
	addInt(KeyMinChamberTemp, m.MinChamberTemp)
	addInt(KeyMaxChamberTemp, m.MaxChamberTemp)
	addInt(KeyChamberTemp, m.ChamberTemp)
	addInt(KeyDryingTemp, m.DryingTemp)
	addInt(KeyDryingTime, m.DryingTimeMin)

	sort.SliceStable(entries, func(i, j int) bool { return entries[i].key < entries[j].key })

	var e Encoder

	e.MapHeader(len(entries))

	for _, en := range entries {
		e.Int(en.key)
		en.write(&e)
	}

	if len(e.Buf) > maxSectionBytes {
		return nil, fmt.Errorf("%w: the main section is %d bytes, at most %d", ErrTooSmall, len(e.Buf), maxSectionBytes)
	}

	return e.Buf, nil
}

// DecodeMain reads the fields this package knows from a decoded main
// section, and derives the UUIDs the tag leaves out. uid is the tag UID for
// deriving instance_uuid; it may be nil.
func DecodeMain(main Item, uid []byte) Material {
	var m Material

	text := func(key int64) string {
		if v, ok := main.Get(key); ok && v.Kind == KindText {
			return v.Text
		}

		return ""
	}
	num := func(key int64) float64 {
		if v, ok := main.Get(key); ok {
			if f, ok := v.Number(); ok {
				return f
			}
		}

		return 0
	}
	integer := func(key int64) int { return int(num(key)) }
	uuid := func(key int64) UUID {
		var u UUID

		if v, ok := main.Get(key); ok && v.Kind == KindBytes && len(v.Bytes) == 16 {
			copy(u[:], v.Bytes)
		}

		return u
	}

	m.Name = text(KeyMaterialName)
	m.Brand = text(KeyBrandName)
	m.Abbreviation = text(KeyMaterialAbbrev)
	m.InstanceUUID = uuid(KeyInstanceUUID)
	m.PackageUUID = uuid(KeyPackageUUID)
	m.MaterialUUID = uuid(KeyMaterialUUID)
	m.BrandUUID = uuid(KeyBrandUUID)

	if m.BrandUUID.IsZero() && m.Brand != "" {
		m.BrandUUID = BrandUUID(m.Brand)
	}

	if m.MaterialUUID.IsZero() && !m.BrandUUID.IsZero() && m.Name != "" {
		m.MaterialUUID = MaterialUUID(m.BrandUUID, m.Name)
	}

	if m.PackageUUID.IsZero() && !m.BrandUUID.IsZero() {
		if v, ok := main.Get(KeyGTIN); ok && v.Kind == KindUint {
			m.PackageUUID = PackageUUID(m.BrandUUID, v.Uint)
		}
	}

	if m.InstanceUUID.IsZero() && len(uid) == 8 {
		m.InstanceUUID = InstanceUUID(uid)
	}

	m.Class = "FFF"
	if v, ok := main.Get(KeyMaterialClass); ok {
		if k, _ := v.Int(); k == KeyMaterialClassSLA {
			m.Class = "SLA"
		}
	}

	if v, ok := main.Get(KeyMaterialType); ok {
		if k, ok := v.Int(); ok {
			m.Type, _ = MaterialTypeName(k)
		}
	}

	if v, ok := main.Get(KeyPrimaryColor); ok && v.Kind == KindBytes && (len(v.Bytes) == 3 || len(v.Bytes) == 4) {
		m.ColorRGBA = append([]byte(nil), v.Bytes...)
	}

	if v, ok := main.Get(KeyTags); ok && v.Kind == KindArray {
		for _, el := range v.Array {
			if k, ok := el.Int(); ok {
				if name, ok := tagName(k); ok {
					m.Tags = append(m.Tags, name)
				}
			}
		}
	}

	m.NominalNetWeightG = num(KeyNominalNetWeight)
	m.ActualNetWeightG = num(KeyActualNetWeight)
	m.EmptyContainerG = num(KeyEmptyContainer)
	m.Density = num(KeyDensity)
	m.FilamentDiameterMM = num(KeyFilamentDiameter)
	m.TransmissionDist = num(KeyTransmissionDist)
	m.MinPrintTemp = integer(KeyMinPrintTemp)
	m.MaxPrintTemp = integer(KeyMaxPrintTemp)
	m.PreheatTemp = integer(KeyPreheatTemp)
	m.MinBedTemp = integer(KeyMinBedTemp)
	m.MaxBedTemp = integer(KeyMaxBedTemp)
	m.MinChamberTemp = integer(KeyMinChamberTemp)
	m.MaxChamberTemp = integer(KeyMaxChamberTemp)
	m.ChamberTemp = integer(KeyChamberTemp)
	m.DryingTemp = integer(KeyDryingTemp)
	m.DryingTimeMin = integer(KeyDryingTime)

	return m
}

// ColorHex is the colour as #RRGGBBAA, or "" when the tag has none.
func (m Material) ColorHex() string {
	switch len(m.ColorRGBA) {
	case 3:
		return "#" + strings.ToUpper(hex.EncodeToString(m.ColorRGBA)) + "FF"
	case 4:
		return "#" + strings.ToUpper(hex.EncodeToString(m.ColorRGBA))
	default:
		return ""
	}
}

// ParseColor reads #RRGGBB or #RRGGBBAA into 3 or 4 bytes. Anything else is
// nil.
func ParseColor(s string) []byte {
	s = strings.TrimPrefix(strings.TrimSpace(s), "#")
	if len(s) != 6 && len(s) != 8 {
		return nil
	}

	b, err := hex.DecodeString(s)
	if err != nil {
		return nil
	}

	if len(b) == 4 && b[3] == 0xff {
		return b[:3]
	}

	return b
}
