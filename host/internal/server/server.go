// Package server exposes the HTTP API, WebSocket live feed and the embedded
// browser configurator, and orchestrates metrics, device link and scene rules.
package server

import (
	"context"
	"encoding/json"
	"errors"
	"io/fs"
	"net/http"
	"strings"
	"sync"
	"time"

	"passport-dash/internal/device"
	"passport-dash/internal/metrics"
	"passport-dash/internal/model"
	"passport-dash/internal/scenes"
	"passport-dash/internal/store"
	"passport-dash/internal/web"
)

// Options configures the server; zero values fall back to stored settings.
type Options struct {
	Store          *store.Store
	Metrics        *metrics.Collector
	Manager        *device.Manager
	Version        string
	SerialOverride string // "" = use settings; "auto" | "off" | port name
	BLEOverride    string // "" = use settings; "off" | "auto"
	DataHzOverride float64
	Logf           func(format string, args ...any)
}

// Server is the HTTP + orchestration layer.
type Server struct {
	opts Options
	st   *store.Store
	mgr  *device.Manager
	col  *metrics.Collector
	logf func(format string, args ...any)
	mux  *http.ServeMux
	hub  *wsHub

	mu             sync.Mutex
	busy           string
	deviceAssets   []device.AssetInfo
	deviceAssetsAt time.Time
	ports          []device.PortInfo
	activeRule     string
	activeRuleAt   time.Time
	activeRuleHold time.Duration
	pendingRule    string
	pendingRuleAt  time.Time
}

// New builds a server.
func New(opts Options) (*Server, error) {
	if opts.Store == nil || opts.Metrics == nil || opts.Manager == nil {
		return nil, errors.New("server: missing dependencies")
	}
	if opts.Version == "" {
		opts.Version = "dev"
	}
	if opts.Logf == nil {
		opts.Logf = func(string, ...any) {}
	}
	s := &Server{
		opts: opts,
		st:   opts.Store,
		mgr:  opts.Manager,
		col:  opts.Metrics,
		logf: opts.Logf,
		mux:  http.NewServeMux(),
		hub:  newWSHub(),
	}
	s.routes()
	return s, nil
}

// Handler returns the HTTP handler.
func (s *Server) Handler() http.Handler { return s.mux }

func (s *Server) routes() {
	staticFS, err := fs.Sub(web.Files, "static")
	if err != nil {
		panic(err)
	}
	fileServer := http.FileServer(http.FS(staticFS))
	s.mux.HandleFunc("/", func(w http.ResponseWriter, r *http.Request) {
		if strings.HasPrefix(r.URL.Path, "/api/") {
			http.NotFound(w, r)
			return
		}
		if r.URL.Path == "/" || r.URL.Path == "/index.html" {
			w.Header().Set("Cache-Control", "no-cache")
		}
		fileServer.ServeHTTP(w, r)
	})

	s.mux.HandleFunc("/api/state", s.handleState)
	s.mux.HandleFunc("/api/draft", s.handleDraft)
	s.mux.HandleFunc("/api/apply", s.handleApply)
	s.mux.HandleFunc("/api/read", s.handleRead)
	s.mux.HandleFunc("/api/page", s.handlePage)
	s.mux.HandleFunc("/api/scenes", s.handleScenes)
	s.mux.HandleFunc("/api/assets", s.handleAssets)
	s.mux.HandleFunc("/api/assets/", s.handleAssetItem)
	s.mux.HandleFunc("/api/settings", s.handleSettings)
	s.mux.HandleFunc("/api/ping", s.handlePing)
	s.mux.HandleFunc("/api/ports", s.handlePorts)
	s.mux.HandleFunc("/api/ws", s.handleWS)
}

// Run starts the background loops and blocks until ctx is cancelled.
func (s *Server) Run(ctx context.Context) {
	s.mgr.SetDataProvider(func() map[string]any { return s.col.Snapshot() })
	s.mgr.SetConnector(s.connector)
	go s.mgr.Run(ctx)
	go s.metricsPusher(ctx)
	go s.sceneLoop(ctx)
	go s.statusLoop(ctx)
	go s.liveLoop(ctx)

	events, unsub := s.mgr.Subscribe()
	defer unsub()
	for {
		select {
		case <-ctx.Done():
			return
		case ev := <-events:
			switch ev.T {
			case "link.up":
				go s.onConnect(ctx)
			}
		}
	}
}

func (s *Server) connector(ctx context.Context, onBytes func([]byte), onDown func(error)) (device.Link, error) {
	var serialPort string
	bleOn := true
	s.st.Read(func(st *store.State) {
		serialPort = st.Settings.SerialPort
		bleOn = st.Settings.BLE
	})
	if s.opts.SerialOverride != "" {
		serialPort = s.opts.SerialOverride
	}
	if s.opts.BLEOverride == "off" {
		bleOn = false
	}
	var lastErr error
	if serialPort != "off" {
		name := serialPort
		if name == "" || name == "auto" {
			// Opening the USB Serial/JTAG port resets the chip, so the port
			// disappears briefly while it re-enumerates. Wait for it to come
			// back before falling back to BLE, otherwise a replug would
			// silently downgrade a wired link to Bluetooth.
			deadline := time.Now().Add(3 * time.Second)
			for {
				name = device.FindPassportPort()
				if name != "" || time.Now().After(deadline) {
					break
				}
				select {
				case <-ctx.Done():
					return nil, ctx.Err()
				case <-time.After(150 * time.Millisecond):
				}
			}
		}
		if name != "" {
			if l, err := device.OpenSerial(name, onBytes, onDown); err == nil {
				return l, nil
			} else {
				lastErr = err
			}
		} else {
			lastErr = errors.New("未发现 Passport USB 串口")
		}
	}
	if bleOn {
		if l, err := device.OpenBLE(ctx, 4*time.Second, onBytes, onDown); err == nil {
			return l, nil
		} else {
			lastErr = err
		}
	}
	if lastErr == nil {
		lastErr = errors.New("USB 与蓝牙均已关闭")
	}
	return nil, lastErr
}

func (s *Server) onConnect(parent context.Context) {
	ctx, cancel := context.WithTimeout(parent, 10*time.Second)
	defer cancel()
	hello, err := s.mgr.Hello(ctx)
	if err != nil {
		s.logf("握手失败: %v", err)
		return
	}
	st, err := s.mgr.GetStatus(ctx)
	if err != nil {
		s.logf("读取设备状态失败: %v", err)
		return
	}
	fw, _ := hello["fw"].(string)
	src := s.mgr.CurrentSource()
	linkDesc := s.mgr.State().Link
	_ = s.st.Update(func(state *store.State) {
		state.Device = store.DeviceRecord{
			ID: "passport-dash", Name: "Passport-Dash", Transport: string(src),
			Address: linkDesc, FW: fw, LastSeen: time.Now(),
		}
	})
	s.refreshAssets(ctx)

	var haveApplied bool
	var appliedHash string
	var draftNil bool
	s.st.Read(func(state *store.State) {
		haveApplied = state.Applied != nil
		appliedHash = state.AppliedHash
		draftNil = state.Draft == nil
	})
	devHash, _ := st["hash"].(string)
	if devHash != "" && devHash != "default" && (!haveApplied || devHash != appliedHash) {
		if cfg, h, err := s.mgr.GetConfig(ctx); err == nil {
			_ = s.st.Update(func(state *store.State) {
				state.Applied = cfg
				state.AppliedHash = h
				state.AppliedAt = time.Now()
				if state.Draft == nil {
					state.Draft = cfg
				}
			})
			s.logf("已同步设备上的配置 hash=%s", h)
		}
	} else if draftNil && haveApplied {
		_ = s.st.Update(func(state *store.State) {
			if state.Draft == nil {
				state.Draft = state.Applied
			}
		})
	}
	_ = s.mgr.PushData(s.col.Snapshot())
}

func (s *Server) metricsPusher(ctx context.Context) {
	t := time.NewTicker(100 * time.Millisecond)
	defer t.Stop()
	var last time.Time
	for {
		select {
		case <-ctx.Done():
			return
		case now := <-t.C:
			hz := s.dataHz()
			interval := time.Duration(float64(time.Second) / hz)
			if now.Sub(last) < interval {
				continue
			}
			if s.mgr.Connected() {
				last = now
				_ = s.mgr.PushData(s.col.Snapshot())
			}
		}
	}
}

func (s *Server) dataHz() float64 {
	hz := 0.0
	if s.opts.DataHzOverride > 0 {
		hz = s.opts.DataHzOverride
	} else {
		s.st.Read(func(st *store.State) { hz = st.Settings.DataHz })
	}
	if hz < 0.2 {
		hz = 0.2
	}
	if hz > 10 {
		hz = 10
	}
	return hz
}

func (s *Server) sceneLoop(ctx context.Context) {
	t := time.NewTicker(time.Second)
	defer t.Stop()
	for {
		select {
		case <-ctx.Done():
			return
		case <-t.C:
			s.evalScenes(ctx)
		}
	}
}

func (s *Server) evalScenes(ctx context.Context) {
	if !s.mgr.Connected() {
		s.mu.Lock()
		s.activeRule = ""
		s.pendingRule = ""
		s.mu.Unlock()
		return
	}
	var rules []scenes.Rule
	var pageIDs []string
	s.st.Read(func(st *store.State) {
		rules = append(rules, st.Scenes...)
		if st.Applied != nil {
			for _, p := range st.Applied.Pages {
				pageIDs = append(pageIDs, p.ID)
			}
		}
	})
	if len(rules) == 0 {
		s.mu.Lock()
		s.activeRule = ""
		s.pendingRule = ""
		s.mu.Unlock()
		return
	}
	metricsSnap := s.col.Snapshot()
	idx := scenes.Evaluate(rules, metricsSnap)
	now := time.Now()

	s.mu.Lock()
	active := s.activeRule
	var activeRule scenes.Rule
	if active != "" {
		for _, r := range rules {
			if r.ID == active {
				activeRule = r
				break
			}
		}
	}
	// Keep the active rule at least HoldSec while it still matches.
	if active != "" && activeRule.ID != "" && now.Sub(s.activeRuleAt) < time.Duration(activeRule.HoldSec)*time.Second {
		if idx >= 0 && rules[idx].ID == active {
			s.mu.Unlock()
			return
		}
		if idx < 0 {
			// active rule no longer matches; allow switching
		} else {
			s.mu.Unlock()
			return
		}
	}
	if idx < 0 {
		s.activeRule = ""
		s.pendingRule = ""
		s.mu.Unlock()
		return
	}
	r := rules[idx]
	if r.ID == active {
		s.pendingRule = ""
		s.mu.Unlock()
		return
	}
	if s.pendingRule != r.ID {
		s.pendingRule = r.ID
		s.pendingRuleAt = now
		s.mu.Unlock()
		return
	}
	if now.Sub(s.pendingRuleAt) < 1200*time.Millisecond {
		s.mu.Unlock()
		return
	}
	target := scenes.PageIndex(r, pageIDs)
	s.mu.Unlock()

	rctx, cancel := context.WithTimeout(ctx, 3*time.Second)
	defer cancel()
	if err := s.mgr.SetPage(rctx, target); err != nil {
		s.logf("场景规则 %s 切换页面失败: %v", r.Name, err)
		return
	}
	s.logf("场景规则 %s 命中，切换到第 %d 页", r.Name, target+1)
	s.mu.Lock()
	s.activeRule = r.ID
	s.activeRuleAt = now
	s.pendingRule = ""
	s.mu.Unlock()
}

func (s *Server) statusLoop(ctx context.Context) {
	t := time.NewTicker(3 * time.Second)
	defer t.Stop()
	lastAssets := time.Time{}
	statusFails := 0
	for {
		select {
		case <-ctx.Done():
			return
		case <-t.C:
			if !s.mgr.Connected() {
				statusFails = 0
				continue
			}
			gctx, cancel := context.WithTimeout(ctx, 2*time.Second)
			st, err := s.mgr.GetStatus(gctx)
			cancel()
			if err != nil {
				if ctx.Err() != nil {
					return
				}
				statusFails++
				if statusFails >= 3 {
					s.logf("设备状态连续 %d 次无响应，重连链路: %v", statusFails, err)
					s.mgr.ForceReconnect("设备无响应，正在重连")
					statusFails = 0
				}
			} else {
				statusFails = 0
				if fw, _ := st["fw"].(string); fw != "" {
					_ = s.st.Update(func(state *store.State) {
						if state.Device.FW != fw {
							state.Device.FW = fw
							state.Device.LastSeen = time.Now()
						}
					})
				}
				if time.Since(lastAssets) > 12*time.Second {
					lastAssets = time.Now()
					actx, acancel := context.WithTimeout(ctx, 3*time.Second)
					s.refreshAssets(actx)
					acancel()
				}
			}
		}
	}
}

func (s *Server) refreshAssets(ctx context.Context) {
	if !s.mgr.Connected() {
		return
	}
	actx, cancel := context.WithTimeout(ctx, 3*time.Second)
	defer cancel()
	items, err := s.mgr.ListAssets(actx)
	if err != nil {
		s.logf("读取设备贴图列表失败: %v", err)
		return
	}
	s.mu.Lock()
	s.deviceAssets = items
	s.deviceAssetsAt = time.Now()
	s.mu.Unlock()
}

func (s *Server) liveLoop(ctx context.Context) {
	t := time.NewTicker(250 * time.Millisecond)
	defer t.Stop()
	portsTick := 0
	for {
		select {
		case <-ctx.Done():
			return
		case <-t.C:
			portsTick++
			if portsTick == 1 || portsTick%8 == 0 {
				ports := device.ListSerialPorts()
				s.mu.Lock()
				s.ports = ports
				s.mu.Unlock()
			}
			// Watchdog: a link whose device stopped sending frames is dead even
			// if the USB/BLE handle is still open. Tear it down so the UI shows
			// offline and Run() can retry.
			if st := s.mgr.State(); st.Connected && !st.LastSeen.IsZero() &&
				time.Since(st.LastSeen) > 5*time.Second {
				s.mgr.ForceReconnect("设备超过 5 秒无响应，正在重连")
			}
			s.broadcastLive()
		}
	}
}

func (s *Server) broadcastLive() {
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
	b, err := json.Marshal(p)
	if err != nil {
		return
	}
	s.hub.broadcast(b)
}

func (s *Server) setBusy(v string) {
	s.mu.Lock()
	s.busy = v
	s.mu.Unlock()
}

// ---- small HTTP helpers ----

func writeJSON(w http.ResponseWriter, status int, v any) {
	w.Header().Set("Content-Type", "application/json; charset=utf-8")
	w.Header().Set("Cache-Control", "no-store")
	w.WriteHeader(status)
	_ = json.NewEncoder(w).Encode(v)
}

func writeOK(w http.ResponseWriter, v any) {
	if v == nil {
		v = map[string]any{"ok": true}
	}
	if m, ok := v.(map[string]any); ok {
		if _, has := m["ok"]; !has {
			m["ok"] = true
		}
	}
	writeJSON(w, http.StatusOK, v)
}

func writeErr(w http.ResponseWriter, status int, msg string) {
	writeJSON(w, status, map[string]any{"ok": false, "error": msg})
}

func decodeBody(r *http.Request, v any) error {
	defer r.Body.Close()
	dec := json.NewDecoder(http.MaxBytesReader(nil, r.Body, 1<<20))
	return dec.Decode(v)
}

// DraftMeta describes the current draft for the UI.
type DraftMeta struct {
	Hash   string   `json:"hash"`
	Bytes  int      `json:"bytes"`
	Errors []string `json:"errors,omitempty"`
}

func draftMeta(cfg *model.Config) DraftMeta {
	if cfg == nil {
		return DraftMeta{}
	}
	work := *cfg
	_ = work.Normalize()
	body, err := work.CanonicalJSON()
	if err != nil {
		return DraftMeta{Errors: []string{err.Error()}}
	}
	meta := DraftMeta{Bytes: len(body)}
	if sum, err := work.Hash(); err == nil {
		meta.Hash = sum
	}
	if err := work.Validate(); err != nil {
		meta.Errors = append(meta.Errors, err.Error())
	}
	return meta
}

func fmtErr(err error) string {
	if err == nil {
		return ""
	}
	return err.Error()
}
