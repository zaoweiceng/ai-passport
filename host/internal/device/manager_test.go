package device

import (
	"context"
	"encoding/json"
	"errors"
	"sync"
	"testing"
	"time"

	"passport-dash/internal/protocol"
)

// fakeLink is an in-memory Link driven by a test connector.
type fakeLink struct {
	src     Source
	onBytes func([]byte)
	sent    chan []byte
	closed  chan struct{}
	once    sync.Once
}

func newFakeLink(src Source, onBytes func([]byte)) *fakeLink {
	return &fakeLink{src: src, onBytes: onBytes, sent: make(chan []byte, 16), closed: make(chan struct{})}
}

func (l *fakeLink) Source() Source      { return l.src }
func (l *fakeLink) Description() string { return "fake" }
func (l *fakeLink) Close() error        { l.once.Do(func() { close(l.closed) }); return nil }
func (l *fakeLink) SendFrame(b []byte) error {
	select {
	case l.sent <- append([]byte(nil), b...):
		return nil
	case <-l.closed:
		return errors.New("link closed")
	}
}

func (l *fakeLink) reply(f protocol.Frame, msg map[string]any) {
	body, err := json.Marshal(msg)
	if err != nil {
		return
	}
	raw, err := protocol.Encode(protocol.FrameJSON, f.Seq|0x80, body)
	if err != nil {
		return
	}
	l.onBytes(raw)
}

// TestSetConnectorKickKeepsFirstSession guards against a stale kick from
// SetConnector tearing down the first session right after it connects. That
// bug closed the freshly opened USB serial port, which reset the device and
// silently downgraded the link to BLE.
func TestSetConnectorKickKeepsFirstSession(t *testing.T) {
	m := NewManager(nil)
	links := make(chan *fakeLink, 4)
	m.SetConnector(func(ctx context.Context, onBytes func([]byte), onDown func(error)) (Link, error) {
		l := newFakeLink(SourceUSB, onBytes)
		links <- l
		return l, nil
	})
	ctx, cancel := context.WithCancel(context.Background())
	defer cancel()
	go m.Run(ctx)

	var l *fakeLink
	select {
	case l = <-links:
	case <-time.After(2 * time.Second):
		t.Fatal("connector was not called")
	}
	deadline := time.After(350 * time.Millisecond)
	for {
		select {
		case <-l.closed:
			t.Fatal("first session was closed right after connect (stale kick)")
		case <-deadline:
			if !m.Connected() {
				t.Fatal("manager reports not connected")
			}
			return
		case <-time.After(20 * time.Millisecond):
		}
	}
}

// TestHelloRetriesWhileDeviceBoots simulates a device that ignores the first
// two handshakes (it is still booting after the port-open reset) and answers
// the third one. Hello must keep retrying within its context deadline.
func TestHelloRetriesWhileDeviceBoots(t *testing.T) {
	m := NewManager(nil)
	links := make(chan *fakeLink, 1)
	m.SetConnector(func(ctx context.Context, onBytes func([]byte), onDown func(error)) (Link, error) {
		l := newFakeLink(SourceUSB, onBytes)
		links <- l
		go func() {
			var parser protocol.Parser
			attempts := 0
			for {
				select {
				case <-l.closed:
					return
				case raw := <-l.sent:
					var frames []protocol.Frame
					if err := parser.Feed(raw, func(f protocol.Frame) error {
						frames = append(frames, f)
						return nil
					}); err != nil {
						continue
					}
					for _, f := range frames {
						var msg map[string]any
						if json.Unmarshal(f.Payload, &msg) != nil {
							continue
						}
						if msg["t"] != "hello" {
							continue
						}
						attempts++
						if attempts > 2 {
							l.reply(f, map[string]any{"t": "hello", "ok": true, "v": 1, "proto": 1})
						}
					}
				}
			}
		}()
		return l, nil
	})
	ctx, cancel := context.WithCancel(context.Background())
	defer cancel()
	go m.Run(ctx)

	select {
	case <-links:
	case <-time.After(2 * time.Second):
		t.Fatal("connector was not called")
	}
	for i := 0; i < 100 && !m.Connected(); i++ {
		time.Sleep(10 * time.Millisecond)
	}
	if !m.Connected() {
		t.Fatal("manager not connected")
	}

	hctx, hcancel := context.WithTimeout(ctx, 5*time.Second)
	defer hcancel()
	resp, err := m.Hello(hctx)
	if err != nil {
		t.Fatalf("Hello should have succeeded after retries: %v", err)
	}
	if ok, _ := resp["ok"].(bool); !ok {
		t.Fatalf("unexpected hello reply: %#v", resp)
	}
}
