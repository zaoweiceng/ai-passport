package protocol

import (
	"bytes"
	"encoding/binary"
	"testing"
)

func TestFrameRoundTripWithNoise(t *testing.T) {
	payload := []byte(`{"t":"ping","v":1}`)
	raw, err := Encode(FrameJSON, 9, payload)
	if err != nil {
		t.Fatal(err)
	}
	if len(raw) != len(payload)+Overhead {
		t.Fatalf("length = %d", len(raw))
	}
	stream := append([]byte("I (12) boot: log line\r\n"), raw...)
	stream = append(stream, []byte("more log\r\n")...)

	var p Parser
	var got []Frame
	for i := 0; i < len(stream); i += 3 {
		end := i + 3
		if end > len(stream) {
			end = len(stream)
		}
		if err := p.Feed(stream[i:end], func(f Frame) error {
			// copy outside callback semantics
			cp := Frame{Type: f.Type, Seq: f.Seq, Payload: append([]byte(nil), f.Payload...)}
			got = append(got, cp)
			return nil
		}); err != nil {
			t.Fatal(err)
		}
	}
	if len(got) != 1 {
		t.Fatalf("frames = %d, want 1", len(got))
	}
	if got[0].Type != FrameJSON || got[0].Seq != 9 || !bytes.Equal(got[0].Payload, payload) {
		t.Fatalf("unexpected frame %+v", got[0])
	}
}

func TestCorruptFrameResync(t *testing.T) {
	payload := []byte("abc")
	raw, _ := Encode(FrameJSON, 1, payload)
	bad := append([]byte(nil), raw...)
	bad[len(bad)-1] ^= 0xFF
	stream := append(bad, raw...)
	var p Parser
	var count int
	_ = p.Feed(stream, func(f Frame) error {
		count++
		return nil
	})
	if count != 1 {
		t.Fatalf("count = %d, want 1", count)
	}
}

func TestMaxPayloadAndErrors(t *testing.T) {
	big := bytes.Repeat([]byte{0x5A}, MaxPayload)
	raw, err := Encode(FrameAssetData, 2, big)
	if err != nil || len(raw) != MaxPayload+Overhead {
		t.Fatalf("max frame encode failed: %v len=%d", err, len(raw))
	}
	var p Parser
	var frames int
	var lastLen int
	for off := 0; off < len(raw); off += 100 {
		end := off + 100
		if end > len(raw) {
			end = len(raw)
		}
		_ = p.Feed(raw[off:end], func(f Frame) error {
			frames++
			lastLen = len(f.Payload)
			return nil
		})
	}
	if frames != 1 || lastLen != MaxPayload {
		t.Fatalf("frames=%d lastLen=%d", frames, lastLen)
	}
	if _, err := Encode(FrameJSON, 1, append(big, 1)); err != ErrTooLarge {
		t.Fatalf("want ErrTooLarge, got %v", err)
	}
	if binary.LittleEndian.Uint16(raw[5:7]) != uint16(MaxPayload) {
		t.Fatal("length field mismatch")
	}
}

func TestCRCKnownVectors(t *testing.T) {
	if CRC16([]byte("123456789")) != 0x29B1 {
		t.Fatal("crc16 vector")
	}
	if CRC32([]byte("123456789")) != 0xCBF43926 {
		t.Fatal("crc32 vector")
	}
}
