package server

import (
	"context"
	"encoding/json"
	"net/http"
	"sync"
	"time"

	"github.com/coder/websocket"

	"passport-dash/internal/device"
)

// wsHub fans out JSON snapshots to all connected browser clients.
type wsHub struct {
	mu      sync.Mutex
	clients map[chan []byte]struct{}
}

func newWSHub() *wsHub {
	return &wsHub{clients: make(map[chan []byte]struct{})}
}

func (h *wsHub) add() chan []byte {
	ch := make(chan []byte, 8)
	h.mu.Lock()
	h.clients[ch] = struct{}{}
	h.mu.Unlock()
	return ch
}

func (h *wsHub) remove(ch chan []byte) {
	h.mu.Lock()
	if _, ok := h.clients[ch]; ok {
		delete(h.clients, ch)
		close(ch)
	}
	h.mu.Unlock()
}

func (h *wsHub) broadcast(b []byte) {
	h.mu.Lock()
	for ch := range h.clients {
		select {
		case ch <- b:
		default:
			// Drop the oldest queued snapshot for slow clients.
			select {
			case <-ch:
			default:
			}
			select {
			case ch <- b:
			default:
			}
		}
	}
	h.mu.Unlock()
}

// liveSnapshot builds the same payload that broadcastLive sends, used as the
// first message for a newly connected WebSocket client.
func (s *Server) liveSnapshot() []byte {
	s.mu.Lock()
	busy := s.busy
	assets := append([]device.AssetInfo(nil), s.deviceAssets...)
	ports := append([]device.PortInfo(nil), s.ports...)
	rule := s.activeRule
	s.mu.Unlock()
	p := map[string]any{
		"type":         "live",
		"ts":           time.Now().UnixMilli(),
		"metrics":      s.col.Snapshot(),
		"device":       s.mgr.State(),
		"deviceStatus": s.mgr.DeviceStatus(),
		"busy":         busy,
		"deviceAssets": assets,
		"activeRule":   rule,
		"ports":        ports,
	}
	b, _ := json.Marshal(p)
	return b
}

func (s *Server) handleWS(w http.ResponseWriter, r *http.Request) {
	if r.Method != http.MethodGet {
		writeErr(w, http.StatusMethodNotAllowed, "仅支持 GET")
		return
	}
	conn, err := websocket.Accept(w, r, &websocket.AcceptOptions{InsecureSkipVerify: true})
	if err != nil {
		return
	}
	conn.SetReadLimit(1 << 16)
	ch := s.hub.add()
	defer s.hub.remove(ch)

	ctx, cancel := context.WithCancel(r.Context())
	defer cancel()

	// Initial snapshot so the UI paints immediately.
	if err := conn.Write(ctx, websocket.MessageText, s.liveSnapshot()); err != nil {
		conn.Close(websocket.StatusNormalClosure, "")
		return
	}

	// Reader goroutine: drains client messages (pings/ignored) and detects close.
	readDone := make(chan struct{})
	go func() {
		defer close(readDone)
		for {
			if _, _, err := conn.Read(ctx); err != nil {
				cancel()
				return
			}
		}
	}()

	ticker := time.NewTicker(15 * time.Second)
	defer ticker.Stop()
	for {
		select {
		case <-ctx.Done():
			conn.Close(websocket.StatusNormalClosure, "")
			return
		case b, ok := <-ch:
			if !ok {
				conn.Close(websocket.StatusNormalClosure, "")
				return
			}
			wctx, wcancel := context.WithTimeout(ctx, 3*time.Second)
			err := conn.Write(wctx, websocket.MessageText, b)
			wcancel()
			if err != nil {
				conn.Close(websocket.StatusGoingAway, "")
				return
			}
		case <-ticker.C:
			wctx, wcancel := context.WithTimeout(ctx, 3*time.Second)
			err := conn.Ping(wctx)
			wcancel()
			if err != nil {
				conn.Close(websocket.StatusGoingAway, "")
				return
			}
		case <-readDone:
			return
		}
	}
}
