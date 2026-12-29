package opt

import (
	"encoding/binary"
	"errors"
	"fmt"
)

// MIMEType is the NDEF media type of an OpenPrintTag record.
const MIMEType = "application/vnd.openprinttag"

// BlockSize is the block size of ICODE SLIX2 and of most NFC-V tags.
const BlockSize = 4

// DefaultAuxSize is the auxiliary region the specification recommends.
const DefaultAuxSize = 32

// Format says what a tag holds.
type Format string

// The formats Parse tells apart.
const (
	// FormatBlank is a tag with no capability container, or one whose NDEF
	// message is empty.
	FormatBlank Format = "blank"
	// FormatForeign is NDEF without an OpenPrintTag record.
	FormatForeign Format = "foreign"
	// FormatOpenPrintTag is a tag with an OpenPrintTag record.
	FormatOpenPrintTag Format = "openprinttag"
)

// Errors of Build and Parse.
var (
	ErrTooSmall  = errors.New("opt: the data does not fit the tag")
	ErrMalformed = errors.New("opt: malformed tag memory")
)

// Region is a byte range [Start, End) in the tag memory.
type Region struct {
	Start, End int
}

// Len is the size of the region.
func (r Region) Len() int { return r.End - r.Start }

// Layout is where Build put each part, in tag memory offsets.
type Layout struct {
	Payload Region
	Meta    Region
	Main    Region
	Aux     Region
}

// Build lays out a whole tag memory of capacity bytes holding one
// OpenPrintTag record that fills the tag (technical details §2.2):
//
//	capability container · NDEF TLV · record header · meta · main … · aux … · terminator
//
// main is an encoded main section. The auxiliary region, at least auxSize
// bytes, starts on a block boundary and holds an empty indefinite-length map.
// Unused bytes are zero.
func Build(capacity int, main []byte, auxSize int) ([]byte, Layout, error) {
	if capacity < 64 || capacity%BlockSize != 0 || capacity > 8*0xffff {
		return nil, Layout{}, fmt.Errorf("%w: capacity %d", ErrTooSmall, capacity)
	}

	if auxSize < 16 {
		auxSize = 16
	}

	mem := make([]byte, capacity)

	// The capability container states the data area in units of 8 bytes, so
	// the layout uses the capacity rounded down to them. An ICODE SLIX2 has
	// 316 bytes of user data (its block 79 is a counter): the area is 312,
	// the last 4 bytes stay empty and are never written.
	area := capacity - capacity%8
	pos := capabilityContainer(mem[:area])

	// The record fills everything between the TLV header and the terminator.
	tlvHeader := 2
	message := area - pos - tlvHeader - 1

	if message > 254 {
		tlvHeader = 4
		message = area - pos - tlvHeader - 1
	}

	short := message-(3+len(MIMEType)) <= 255
	recordHeader := 2 + len(MIMEType)

	if short {
		recordHeader++
	} else {
		recordHeader += 4
	}

	payloadLen := message - recordHeader
	payloadStart := pos + tlvHeader + recordHeader
	payloadEnd := payloadStart + payloadLen

	// TLV.
	mem[pos] = 0x03

	if tlvHeader == 2 {
		mem[pos+1] = byte(message)
	} else {
		mem[pos+1] = 0xff
		binary.BigEndian.PutUint16(mem[pos+2:], uint16(message))
	}

	pos += tlvHeader

	// One record: MB, ME, TNF media type, short when it fits.
	flags := byte(0x80 | 0x40 | 0x02)
	if short {
		flags |= 0x10
	}

	mem[pos] = flags
	mem[pos+1] = byte(len(MIMEType))
	pos += 2

	if short {
		mem[pos] = byte(payloadLen)
		pos++
	} else {
		binary.BigEndian.PutUint32(mem[pos:], uint32(payloadLen))
		pos += 4
	}

	pos += copy(mem[pos:], MIMEType)

	// Auxiliary region: block aligned, at the end of the payload.
	auxStart := (payloadEnd - auxSize) / BlockSize * BlockSize
	if auxStart <= payloadStart {
		return nil, Layout{}, fmt.Errorf("%w: no room for the auxiliary region", ErrTooSmall)
	}

	var meta Encoder

	meta.MapHeader(1)
	meta.Int(2) // aux_region_offset
	meta.Int(int64(auxStart - payloadStart))

	mainStart := payloadStart + len(meta.Buf)
	if len(main) > auxStart-mainStart {
		return nil, Layout{}, fmt.Errorf("%w: the main section is %d bytes and the region %d",
			ErrTooSmall, len(main), auxStart-mainStart)
	}

	copy(mem[payloadStart:], meta.Buf)
	copy(mem[mainStart:], main)
	mem[auxStart] = 0xbf
	mem[auxStart+1] = 0xff
	mem[payloadEnd] = 0xfe

	return mem, Layout{
		Payload: Region{payloadStart, payloadEnd},
		Meta:    Region{payloadStart, mainStart},
		Main:    Region{mainStart, auxStart},
		Aux:     Region{auxStart, payloadEnd},
	}, nil
}

// capabilityContainer writes an NFC Forum Type 5 capability container and
// returns its size. Up to 2040 bytes it is the 4-byte form, beyond that the
// 8-byte form.
func capabilityContainer(mem []byte) int {
	size := len(mem)

	if size <= 2040 {
		mem[0] = 0xe1
		mem[1] = 0x40 // version 1.0, read and write access
		mem[2] = byte(size / 8)
		mem[3] = 0x01 // READ MULTIPLE BLOCKS supported

		return 4
	}

	mem[0] = 0xe2
	mem[1] = 0x40
	mem[2] = 0
	mem[3] = 0x01
	binary.BigEndian.PutUint16(mem[6:], uint16(size/8))

	return 8
}

// Parsed is what Parse found in a tag memory.
type Parsed struct {
	Format  Format
	Layout  Layout
	Meta    Item
	Main    Item
	Aux     Item
	HasAux  bool
	Records int
}

// Parse reads a tag memory as the read operation describes (technical
// details §3.1). A tag without a capability container, or with an empty NDEF
// message, is FormatBlank. Errors are returned only for memory that claims to
// hold an OpenPrintTag record and does not.
func Parse(mem []byte) (Parsed, error) {
	var out Parsed

	pos, ok := ccSize(mem)
	if !ok {
		out.Format = FormatBlank

		return out, nil
	}

	message, found, err := ndefTLV(mem, pos)
	if err != nil || !found || message.Len() == 0 {
		out.Format = FormatBlank

		return out, nil //nolint:nilerr // a damaged TLV area reads as blank: it can be written over.
	}

	payload, records, err := findRecord(mem, message)
	out.Records = records

	if err != nil {
		return out, err
	}

	if payload.Len() == 0 && payload.Start == 0 {
		out.Format = FormatForeign

		return out, nil
	}

	out.Format = FormatOpenPrintTag
	out.Layout.Payload = payload

	return parsePayload(mem, out)
}

func ccSize(mem []byte) (int, bool) {
	if len(mem) < 8 {
		return 0, false
	}

	switch mem[0] {
	case 0xe1:
		return 4, true
	case 0xe2:
		if mem[2] == 0 {
			return 8, true
		}

		return 4, true
	default:
		return 0, false
	}
}

// ndefTLV finds the first NDEF TLV and returns the range of its value.
func ndefTLV(mem []byte, pos int) (Region, bool, error) {
	for pos < len(mem) {
		t := mem[pos]
		pos++

		switch t {
		case 0x00:
			continue
		case 0xfe:
			return Region{}, false, nil
		}

		if pos >= len(mem) {
			return Region{}, false, ErrMalformed
		}

		l := int(mem[pos])
		pos++

		if l == 0xff {
			if pos+2 > len(mem) {
				return Region{}, false, ErrMalformed
			}

			l = int(binary.BigEndian.Uint16(mem[pos:]))
			pos += 2
		}

		if pos+l > len(mem) {
			return Region{}, false, ErrMalformed
		}

		if t == 0x03 {
			return Region{pos, pos + l}, true, nil
		}

		pos += l
	}

	return Region{}, false, nil
}

// findRecord walks the NDEF message and returns the payload of the
// OpenPrintTag record, or an empty region when there is none.
func findRecord(mem []byte, message Region) (Region, int, error) {
	pos, records := message.Start, 0

	for pos < message.End {
		if pos+3 > message.End {
			return Region{}, records, fmt.Errorf("%w: truncated NDEF record", ErrMalformed)
		}

		flags := mem[pos]
		typeLen := int(mem[pos+1])
		pos += 2

		var payloadLen int

		if flags&0x10 != 0 {
			payloadLen = int(mem[pos])
			pos++
		} else {
			if pos+4 > message.End {
				return Region{}, records, fmt.Errorf("%w: truncated NDEF record", ErrMalformed)
			}

			payloadLen = int(binary.BigEndian.Uint32(mem[pos:]))
			pos += 4
		}

		idLen := 0

		if flags&0x08 != 0 {
			if pos >= message.End {
				return Region{}, records, fmt.Errorf("%w: truncated NDEF record", ErrMalformed)
			}

			idLen = int(mem[pos])
			pos++
		}

		if pos+typeLen+idLen+payloadLen > message.End {
			return Region{}, records, fmt.Errorf("%w: NDEF record runs past the message", ErrMalformed)
		}

		recType := string(mem[pos : pos+typeLen])
		pos += typeLen + idLen
		records++

		if flags&0x07 == 0x02 && recType == MIMEType {
			if flags&0x20 != 0 {
				return Region{}, records, fmt.Errorf("%w: chunked OpenPrintTag record", ErrMalformed)
			}

			return Region{pos, pos + payloadLen}, records, nil
		}

		pos += payloadLen

		if flags&0x40 != 0 {
			break
		}
	}

	return Region{}, records, nil
}

func parsePayload(mem []byte, out Parsed) (Parsed, error) {
	p := out.Layout.Payload
	payload := mem[p.Start:p.End]

	meta, n, err := Decode(payload)
	if err != nil || meta.Kind != KindMap {
		return out, fmt.Errorf("%w: meta section: %v", ErrMalformed, err)
	}

	out.Meta = meta
	out.Layout.Meta = Region{p.Start, p.Start + n}

	offset := func(key int64, fallback int) int {
		if v, ok := meta.Get(key); ok {
			if i, ok := v.Int(); ok && i >= 0 && int(i) <= len(payload) {
				return int(i)
			}
		}

		return fallback
	}

	mainOff := offset(0, n)
	auxOff, hasAux := -1, false

	if v, ok := meta.Get(2); ok {
		if i, ok := v.Int(); ok && i >= 0 && int(i) <= len(payload) {
			auxOff, hasAux = int(i), true
		}
	}

	mainEnd := len(payload)
	if hasAux && auxOff > mainOff {
		mainEnd = auxOff
	}

	mainEnd = offset(1, mainEnd-mainOff) + mainOff
	if mainEnd > len(payload) || mainEnd < mainOff {
		return out, fmt.Errorf("%w: main region outside the payload", ErrMalformed)
	}

	main, _, err := Decode(payload[mainOff:mainEnd])
	if err != nil || main.Kind != KindMap {
		return out, fmt.Errorf("%w: main section: %v", ErrMalformed, err)
	}

	out.Main = main
	out.Layout.Main = Region{p.Start + mainOff, p.Start + mainEnd}

	if hasAux {
		auxEnd := len(payload)
		if mainOff > auxOff {
			auxEnd = mainOff
		}

		if v, ok := meta.Get(3); ok {
			if i, ok := v.Int(); ok && i >= 0 && i <= int64(len(payload)-auxOff) {
				auxEnd = auxOff + int(i)
			}
		}

		out.Layout.Aux = Region{p.Start + auxOff, p.Start + auxEnd}

		if aux, _, err := Decode(payload[auxOff:auxEnd]); err == nil && aux.Kind == KindMap {
			out.Aux, out.HasAux = aux, true
		}
	}

	return out, nil
}
