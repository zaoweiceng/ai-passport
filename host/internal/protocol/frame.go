// Package protocol implements the framed byte-stream protocol shared with the device.
package protocol

import (
	"encoding/binary"
	"errors"
	"hash/crc32"
)

const (
	Version    = 1
	Magic0     = 0xAA
	Magic1     = 0x55
	HeaderLen  = 7
	Overhead   = HeaderLen + 2
	MaxPayload = 6144
)

const (
	FrameJSON      = 1
	FrameAssetData = 2
)

var (
	ErrTooLarge = errors.New("frame payload too large")
	ErrShort    = errors.New("buffer too small")
)

// Frame is one decoded protocol frame.
type Frame struct {
	Type    uint8
	Seq     uint8
	Payload []byte
}

// CRC16 implements CRC-16/CCITT-FALSE (poly 0x1021, init 0xFFFF).
func CRC16(data []byte) uint16 {
	crc := uint16(0xFFFF)
	for _, b := range data {
		crc ^= uint16(b) << 8
		for i := 0; i < 8; i++ {
			if crc&0x8000 != 0 {
				crc = (crc << 1) ^ 0x1021
			} else {
				crc <<= 1
			}
		}
	}
	return crc
}

// CRC32 is the IEEE CRC-32 used for asset hashes.
func CRC32(data []byte) uint32 {
	return crc32.ChecksumIEEE(data)
}

// Encode builds a framed packet.
func Encode(typ, seq uint8, payload []byte) ([]byte, error) {
	if len(payload) > MaxPayload {
		return nil, ErrTooLarge
	}
	out := make([]byte, Overhead+len(payload))
	out[0] = Magic0
	out[1] = Magic1
	out[2] = Version
	out[3] = typ
	out[4] = seq
	binary.LittleEndian.PutUint16(out[5:7], uint16(len(payload)))
	copy(out[HeaderLen:], payload)
	crc := CRC16(out[2 : HeaderLen+len(payload)])
	binary.LittleEndian.PutUint16(out[HeaderLen+len(payload):], crc)
	return out, nil
}

// Parser is a resynchronising stream parser tolerant of interleaved log lines.
type Parser struct {
	buf [Overhead + MaxPayload]byte
	n   int
}

// Reset drops any buffered bytes.
func (p *Parser) Reset() { p.n = 0 }

// Feed consumes bytes and calls cb for each complete, CRC-valid frame. The payload
// slice passed to cb is only valid during the callback.
func (p *Parser) Feed(data []byte, cb func(Frame) error) error {
	for len(data) > 0 {
		if p.n == len(p.buf) {
			// Buffer full without a valid frame: drop one byte and resync.
			copy(p.buf[:], p.buf[1:])
			p.n--
			p.resync()
		}
		space := len(p.buf) - p.n
		chunk := len(data)
		if chunk > space {
			chunk = space
		}
		copy(p.buf[p.n:], data[:chunk])
		p.n += chunk
		data = data[chunk:]

		for {
			p.resync()
			if p.n < HeaderLen {
				break
			}
			plen := int(binary.LittleEndian.Uint16(p.buf[5:7]))
			if p.buf[2] != Version || plen > MaxPayload {
				p.drop(1)
				continue
			}
			total := Overhead + plen
			if p.n < total {
				break
			}
			want := binary.LittleEndian.Uint16(p.buf[HeaderLen+plen:])
			got := CRC16(p.buf[2 : HeaderLen+plen])
			if want != got {
				p.drop(1)
				continue
			}
			f := Frame{Type: p.buf[3], Seq: p.buf[4], Payload: append([]byte(nil), p.buf[HeaderLen:HeaderLen+plen]...)}
			// keep parser payload references valid inside callback without extra copies
			f.Payload = p.buf[HeaderLen : HeaderLen+plen]
			remaining := p.n - total
			copy(p.buf[:remaining], p.buf[total:p.n])
			p.n = remaining
			if cb != nil {
				if err := cb(f); err != nil {
					return err
				}
			}
		}
	}
	return nil
}

func (p *Parser) drop(count int) {
	if count >= p.n {
		p.n = 0
		return
	}
	copy(p.buf[:], p.buf[count:p.n])
	p.n -= count
}

func (p *Parser) resync() {
	for p.n > 0 {
		if p.buf[0] != Magic0 {
			next := 1
			for next < p.n && p.buf[next] != Magic0 {
				next++
			}
			p.drop(next)
			continue
		}
		if p.n == 1 {
			return
		}
		if p.buf[1] != Magic1 {
			p.drop(1)
			continue
		}
		return
	}
}
