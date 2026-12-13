package opt

import (
	"encoding/binary"
	"errors"
	"fmt"
	"math"
)

// Kind is the CBOR major type of an item, with floats and simple values
// split out of major type 7.
type Kind int

// The kinds an item can have.
const (
	KindUint Kind = iota
	KindNeg
	KindBytes
	KindText
	KindArray
	KindMap
	KindFloat
	KindBool
	KindNull
	KindUndefined
	KindSimple
)

// Item is one decoded CBOR data item. Maps keep the order they were read in,
// so a section can be written back with unknown keys where they were.
type Item struct {
	Kind  Kind
	Uint  uint64 // KindUint, KindSimple; KindNeg holds -1-Uint
	Float float64
	Bytes []byte
	Text  string
	Bool  bool
	Array []Item
	Map   []Pair
	// Tag is the CBOR tag that wrapped the item, if any. It is kept and not
	// interpreted.
	Tag    uint64
	Tagged bool
}

// Pair is one entry of a map.
type Pair struct {
	Key   Item
	Value Item
}

// Int returns the item as a signed integer when it is one.
func (it Item) Int() (int64, bool) {
	switch it.Kind {
	case KindUint:
		if it.Uint > math.MaxInt64 {
			return 0, false
		}

		return int64(it.Uint), true
	case KindNeg:
		if it.Uint > math.MaxInt64 {
			return 0, false
		}

		return -1 - int64(it.Uint), true
	default:
		return 0, false
	}
}

// Number returns the item as a float when it is any kind of number.
func (it Item) Number() (float64, bool) {
	if it.Kind == KindFloat {
		return it.Float, true
	}

	if n, ok := it.Int(); ok {
		return float64(n), true
	}

	return 0, false
}

// Get returns the value under an integer key of a map item.
func (it Item) Get(key int64) (Item, bool) {
	for _, p := range it.Map {
		if k, ok := p.Key.Int(); ok && k == key {
			return p.Value, true
		}
	}

	return Item{}, false
}

// ErrCBOR is returned for input that is not well-formed CBOR.
var ErrCBOR = errors.New("opt: malformed CBOR")

const maxDepth = 16

// Decode reads one data item from the start of b and returns it with the
// number of bytes it took. Bytes after the item are left alone: a region may
// be padded.
func Decode(b []byte) (Item, int, error) {
	d := decoder{b: b}

	it, err := d.item(0)
	if err != nil {
		return Item{}, 0, err
	}

	return it, d.pos, nil
}

type decoder struct {
	b   []byte
	pos int
}

func (d *decoder) fail(format string, a ...any) error {
	return fmt.Errorf("%w at byte %d: %s", ErrCBOR, d.pos, fmt.Sprintf(format, a...))
}

func (d *decoder) byte() (byte, error) {
	if d.pos >= len(d.b) {
		return 0, d.fail("unexpected end")
	}

	c := d.b[d.pos]
	d.pos++

	return c, nil
}

func (d *decoder) take(n uint64) ([]byte, error) {
	if n > uint64(len(d.b)-d.pos) {
		return nil, d.fail("length %d runs past the end", n)
	}

	out := d.b[d.pos : d.pos+int(n)]
	d.pos += int(n)

	return out, nil
}

// argument reads the argument of an initial byte. indefinite is true for
// additional information 31.
func (d *decoder) argument(info byte) (value uint64, indefinite bool, err error) {
	switch {
	case info < 24:
		return uint64(info), false, nil
	case info == 24:
		b, err := d.take(1)
		if err != nil {
			return 0, false, err
		}

		return uint64(b[0]), false, nil
	case info == 25:
		b, err := d.take(2)
		if err != nil {
			return 0, false, err
		}

		return uint64(binary.BigEndian.Uint16(b)), false, nil
	case info == 26:
		b, err := d.take(4)
		if err != nil {
			return 0, false, err
		}

		return uint64(binary.BigEndian.Uint32(b)), false, nil
	case info == 27:
		b, err := d.take(8)
		if err != nil {
			return 0, false, err
		}

		return binary.BigEndian.Uint64(b), false, nil
	case info == 31:
		return 0, true, nil
	default:
		return 0, false, d.fail("reserved additional information %d", info)
	}
}

func (d *decoder) atBreak() bool {
	return d.pos < len(d.b) && d.b[d.pos] == 0xff
}

func (d *decoder) item(depth int) (Item, error) {
	if depth > maxDepth {
		return Item{}, d.fail("nested too deep")
	}

	ib, err := d.byte()
	if err != nil {
		return Item{}, err
	}

	major, info := ib>>5, ib&0x1f

	if major == 7 {
		return d.simple(info)
	}

	arg, indefinite, err := d.argument(info)
	if err != nil {
		return Item{}, err
	}

	switch major {
	case 0:
		return d.definite(indefinite, Item{Kind: KindUint, Uint: arg})
	case 1:
		return d.definite(indefinite, Item{Kind: KindNeg, Uint: arg})
	case 2, 3:
		raw, err := d.str(major, arg, indefinite)
		if err != nil {
			return Item{}, err
		}

		if major == 2 {
			return Item{Kind: KindBytes, Bytes: raw}, nil
		}

		return Item{Kind: KindText, Text: string(raw)}, nil
	case 4:
		return d.array(arg, indefinite, depth)
	case 5:
		return d.mapItem(arg, indefinite, depth)
	default: // 6, a tag
		if indefinite {
			return Item{}, d.fail("indefinite tag")
		}

		inner, err := d.item(depth + 1)
		if err != nil {
			return Item{}, err
		}

		inner.Tag, inner.Tagged = arg, true

		return inner, nil
	}
}

func (d *decoder) definite(indefinite bool, it Item) (Item, error) {
	if indefinite {
		return Item{}, d.fail("indefinite integer")
	}

	return it, nil
}

func (d *decoder) str(major byte, n uint64, indefinite bool) ([]byte, error) {
	if !indefinite {
		raw, err := d.take(n)
		if err != nil {
			return nil, err
		}

		return append([]byte(nil), raw...), nil
	}

	var out []byte

	for !d.atBreak() {
		ib, err := d.byte()
		if err != nil {
			return nil, err
		}

		if ib>>5 != major {
			return nil, d.fail("chunk of another type in an indefinite string")
		}

		n, ind, err := d.argument(ib & 0x1f)
		if err != nil {
			return nil, err
		}

		if ind {
			return nil, d.fail("nested indefinite string")
		}

		chunk, err := d.take(n)
		if err != nil {
			return nil, err
		}

		out = append(out, chunk...)
	}

	d.pos++ // the break

	return out, nil
}

func (d *decoder) array(n uint64, indefinite bool, depth int) (Item, error) {
	it := Item{Kind: KindArray}

	for i := uint64(0); indefinite || i < n; i++ {
		if indefinite && d.atBreak() {
			d.pos++

			break
		}

		el, err := d.item(depth + 1)
		if err != nil {
			return Item{}, err
		}

		it.Array = append(it.Array, el)
	}

	return it, nil
}

func (d *decoder) mapItem(n uint64, indefinite bool, depth int) (Item, error) {
	it := Item{Kind: KindMap}

	for i := uint64(0); indefinite || i < n; i++ {
		if indefinite && d.atBreak() {
			d.pos++

			break
		}

		k, err := d.item(depth + 1)
		if err != nil {
			return Item{}, err
		}

		v, err := d.item(depth + 1)
		if err != nil {
			return Item{}, err
		}

		it.Map = append(it.Map, Pair{Key: k, Value: v})
	}

	return it, nil
}

func (d *decoder) simple(info byte) (Item, error) {
	switch {
	case info == 20:
		return Item{Kind: KindBool, Bool: false}, nil
	case info == 21:
		return Item{Kind: KindBool, Bool: true}, nil
	case info == 22:
		return Item{Kind: KindNull}, nil
	case info == 23:
		return Item{Kind: KindUndefined}, nil
	case info < 20:
		return Item{Kind: KindSimple, Uint: uint64(info)}, nil
	case info == 24:
		b, err := d.take(1)
		if err != nil {
			return Item{}, err
		}

		return Item{Kind: KindSimple, Uint: uint64(b[0])}, nil
	case info == 25:
		b, err := d.take(2)
		if err != nil {
			return Item{}, err
		}

		return Item{Kind: KindFloat, Float: halfToFloat(binary.BigEndian.Uint16(b))}, nil
	case info == 26:
		b, err := d.take(4)
		if err != nil {
			return Item{}, err
		}

		return Item{Kind: KindFloat, Float: float64(math.Float32frombits(binary.BigEndian.Uint32(b)))}, nil
	case info == 27:
		b, err := d.take(8)
		if err != nil {
			return Item{}, err
		}

		return Item{Kind: KindFloat, Float: math.Float64frombits(binary.BigEndian.Uint64(b))}, nil
	case info == 31:
		return Item{}, d.fail("break outside an indefinite container")
	default:
		return Item{}, d.fail("reserved simple value %d", info)
	}
}

func halfToFloat(h uint16) float64 {
	sign := 1.0
	if h&0x8000 != 0 {
		sign = -1
	}

	exp := int(h>>10) & 0x1f
	frac := float64(h & 0x3ff)

	switch exp {
	case 0:
		return sign * math.Ldexp(frac, -24)
	case 31:
		if frac == 0 {
			return sign * math.Inf(1)
		}

		return math.NaN()
	default:
		return sign * math.Ldexp(frac+1024, exp-25)
	}
}

// Encoder appends CBOR items to a buffer. It writes the shortest form of
// every argument, so its output is canonical for what it writes.
type Encoder struct {
	Buf []byte
}

func (e *Encoder) head(major byte, arg uint64) {
	switch {
	case arg < 24:
		e.Buf = append(e.Buf, major<<5|byte(arg))
	case arg <= math.MaxUint8:
		e.Buf = append(e.Buf, major<<5|24, byte(arg))
	case arg <= math.MaxUint16:
		e.Buf = append(e.Buf, major<<5|25)
		e.Buf = binary.BigEndian.AppendUint16(e.Buf, uint16(arg))
	case arg <= math.MaxUint32:
		e.Buf = append(e.Buf, major<<5|26)
		e.Buf = binary.BigEndian.AppendUint32(e.Buf, uint32(arg))
	default:
		e.Buf = append(e.Buf, major<<5|27)
		e.Buf = binary.BigEndian.AppendUint64(e.Buf, arg)
	}
}

// Int writes an integer.
func (e *Encoder) Int(v int64) {
	if v >= 0 {
		e.head(0, uint64(v))

		return
	}

	e.head(1, uint64(-1-v))
}

// Number writes v as an integer when it is whole and as the smallest float
// that holds it exactly otherwise (single precision, or double).
func (e *Encoder) Number(v float64) {
	if v == math.Trunc(v) && math.Abs(v) < 1<<53 {
		e.Int(int64(v))

		return
	}

	if f := float32(v); float64(f) == v {
		e.Buf = append(e.Buf, 0xfa)
		e.Buf = binary.BigEndian.AppendUint32(e.Buf, math.Float32bits(f))

		return
	}

	e.Buf = append(e.Buf, 0xfb)
	e.Buf = binary.BigEndian.AppendUint64(e.Buf, math.Float64bits(v))
}

// Float32 writes v as a single-precision float, whole or not. Use it for
// values the reader expects as a float.
func (e *Encoder) Float32(v float32) {
	e.Buf = append(e.Buf, 0xfa)
	e.Buf = binary.BigEndian.AppendUint32(e.Buf, math.Float32bits(v))
}

// Bytes writes a byte string.
func (e *Encoder) Bytes(b []byte) {
	e.head(2, uint64(len(b)))
	e.Buf = append(e.Buf, b...)
}

// Text writes a text string.
func (e *Encoder) Text(s string) {
	e.head(3, uint64(len(s)))
	e.Buf = append(e.Buf, s...)
}

// ArrayHeader starts an array of n items.
func (e *Encoder) ArrayHeader(n int) { e.head(4, uint64(n)) }

// MapHeader starts a map of n pairs.
func (e *Encoder) MapHeader(n int) { e.head(5, uint64(n)) }

// MapStart starts a map of indefinite length. End it with Break.
func (e *Encoder) MapStart() { e.Buf = append(e.Buf, 0xbf) }

// Break ends an indefinite-length container.
func (e *Encoder) Break() { e.Buf = append(e.Buf, 0xff) }

// Item writes a decoded item back, in the shape it was read: definite
// containers, its tag if it had one, its float as a double.
func (e *Encoder) Item(it Item) {
	if it.Tagged {
		e.head(6, it.Tag)
	}

	switch it.Kind {
	case KindUint:
		e.head(0, it.Uint)
	case KindNeg:
		e.head(1, it.Uint)
	case KindBytes:
		e.Bytes(it.Bytes)
	case KindText:
		e.Text(it.Text)
	case KindArray:
		e.ArrayHeader(len(it.Array))

		for _, el := range it.Array {
			e.Item(el)
		}
	case KindMap:
		e.MapHeader(len(it.Map))

		for _, p := range it.Map {
			e.Item(p.Key)
			e.Item(p.Value)
		}
	case KindFloat:
		e.Number(it.Float)
	case KindBool:
		if it.Bool {
			e.Buf = append(e.Buf, 0xf5)
		} else {
			e.Buf = append(e.Buf, 0xf4)
		}
	case KindNull:
		e.Buf = append(e.Buf, 0xf6)
	case KindUndefined:
		e.Buf = append(e.Buf, 0xf7)
	case KindSimple:
		if it.Uint < 24 {
			e.Buf = append(e.Buf, 0xe0|byte(it.Uint))
		} else {
			e.Buf = append(e.Buf, 0xf8, byte(it.Uint))
		}
	}
}
