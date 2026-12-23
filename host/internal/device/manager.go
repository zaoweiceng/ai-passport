// Package device implements the host side of the Passport link: USB serial,
// BLE GATT and the shared request/response session manager.
package device

import (
	"context"
	"errors"
	"sync"
	"time"

	"passport-dash/internal/model"
	"passport-dash/internal/protocol"
)

// Source identifies the physical transport of a link.
type Source string

const (
	SourceUSB Source = "usb"
	SourceBLE Source = "ble"
)

// Link is a byte-stream transport carrying protocol frames.
type Link interface {
	Source() Source
	Description() string
	SendFrame(frame []byte) error
	Close() error
}

// Event is a message pushed by the device (evt, hello, status, ...).
type Event struct {
	T    string         `json:"t"`
	Data map[string]any `json:"data,omitempty"`
	At   time.Time      `json:"at"`
}

// State is a snapshot of the link state for the UI.
type State struct {
	Connected   bool           `json:"connected"`
	Source      string         `json:"source"`
	Link        string         `json:"link"`
	LastError   string         `json:"lastError,omitempty"`
	LastSeen    time.Time      `json:"lastSeen"`
	ConnectedAt time.Time      `json:"connectedAt"`
	RxFrames    uint64         `json:"rxFrames"`
	TxFrames    uint64         `json:"txFrames"`
	Device      map[string]any `json:"device,omitempty"`
}

// Connector opens a link. It is called repeatedly until it succeeds and must
// respect ctx cancellation. onBytes receives raw bytes; onDown reports a link loss.
type Connector func(ctx context.Context, onBytes func([]byte), onDown func(error)) (Link, error)

// Manager owns the active link, the frame parser and request/response matching.
type Manager struct {
	mu        sync.Mutex
	link      Link
	sess      *session
	parser    protocol.Parser
	waiters   []*waiter
	subs      map[chan Event]struct{}
	state     State
	seq       uint8
	connector Connector
	dataFn    func() map[string]any
	logf      func(format string, args ...any)
	txMu      sync.Mutex // serialises request/response transactions
	kick      chan struct{}
	// probeStale is set after a link was torn down because the device stopped
	// answering. While it is set, a freshly re-opened link is not reported as
	// connected until the first frame arrives, so the UI stays "offline"
	// instead of flickering online/offline while retrying a dead port.
	probeStale bool
}

type waiter struct {
	match func(map[string]any) bool
	ch    chan map[string]any
}

// NewManager creates a manager; logf may be nil.
func NewManager(logf func(string, ...any)) *Manager {
	if logf == nil {
		logf = func(string, ...any) {}
	}
	return &Manager{
		subs:  map[chan Event]struct{}{},
		logf:  logf,
		kick:  make(chan struct{}, 1),
		state: State{Source: ""},
	}
}

// SetConnector installs the function that opens a link.
func (m *Manager) SetConnector(fn Connector) {
	m.mu.Lock()
	m.connector = fn
	m.mu.Unlock()
	m.Kick()
}

// SetDataProvider installs the callback used to answer device "getdata" requests.
func (m *Manager) SetDataProvider(fn func() map[string]any) {
	m.mu.Lock()
	m.dataFn = fn
	m.mu.Unlock()
}

// Kick asks the reconnect loop to retry immediately (e.g. after settings change).
func (m *Manager) Kick() {
	select {
	case m.kick <- struct{}{}:
	default:
	}
}

// Run keeps a link connected until ctx is cancelled.
func (m *Manager) Run(ctx context.Context) {
	for {
		if ctx.Err() != nil {
			return
		}
		m.mu.Lock()
		conn := m.connector
		m.mu.Unlock()
		if conn == nil {
			select {
			case <-ctx.Done():
				return
			case <-m.kick:
			case <-time.After(200 * time.Millisecond):
			}
			continue
		}
		// Discard a kick queued before the loop started (SetConnector kicks
		// once); otherwise it would tear down the very first session right
		// after attach and close the freshly opened serial port.
		select {
		case <-m.kick:
		default:
		}
		down := make(chan struct{})
		sess := &session{m: m, down: down, ready: make(chan struct{})}
		link, err := conn(ctx, sess.onBytes, sess.onDown)
		if err != nil {
			if ctx.Err() != nil {
				return
			}
			m.mu.Lock()
			m.state.LastError = err.Error()
			m.mu.Unlock()
			select {
			case <-ctx.Done():
				return
			case <-m.kick:
			case <-time.After(1500 * time.Millisecond):
			}
			continue
		}
		sess.link = link
		m.attach(sess)
		m.logf("设备已连接: %s (%s)", link.Description(), link.Source())
		select {
		case <-ctx.Done():
			sess.shutdown()
			return
		case <-down:
		case <-m.kick:
			sess.shutdown()
		}
		select {
		case <-ctx.Done():
			return
		case <-time.After(800 * time.Millisecond):
		}
	}
}

type session struct {
	m        *Manager
	link     Link
	down     chan struct{}
	ready    chan struct{}
	downOnce sync.Once
}

func (s *session) markDown() {
	s.downOnce.Do(func() { close(s.down) })
}

// shutdown is safe to call before attach (e.g. ctx cancelled during connect).

func (s *session) shutdown() {
	if s.link != nil {
		_ = s.link.Close()
	}
	s.m.detach(s)
	s.markDown()
}

func (s *session) onBytes(data []byte) {
	select {
	case <-s.ready:
	case <-s.down:
		return
	}
	s.m.mu.Lock()
	if s.m.link != s.link {
		s.m.mu.Unlock()
		return
	}
	var frames []protocol.Frame
	err := s.m.parser.Feed(data, func(f protocol.Frame) error {
		cp := make([]byte, len(f.Payload))
		copy(cp, f.Payload)
		frames = append(frames, protocol.Frame{Type: f.Type, Seq: f.Seq, Payload: cp})
		return nil
	})
	s.m.state.LastSeen = time.Now()
	s.m.state.RxFrames += uint64(len(frames))
	if len(frames) > 0 {
		s.m.probeStale = false
	}
	s.m.mu.Unlock()
	if err != nil {
		s.m.logf("协议解析错误: %v", err)
		return
	}
	for _, f := range frames {
		s.m.handleFrame(s.link, f)
	}
}

func (s *session) onDown(err error) {
	s.m.mu.Lock()
	if s.m.link == s.link {
		s.m.state.Connected = false
		if err != nil {
			s.m.state.LastError = err.Error()
		}
	}
	s.m.mu.Unlock()
	if err != nil {
		s.m.logf("链路断开: %v", err)
	}
	s.markDown()
}

func (m *Manager) attach(s *session) {
	m.mu.Lock()
	m.link = s.link
	m.sess = s
	m.parser.Reset()
	now := time.Now()
	m.state.Connected = true
	m.state.Source = string(s.link.Source())
	m.state.Link = s.link.Description()
	m.state.LastError = ""
	m.state.LastSeen = now
	m.state.ConnectedAt = now
	m.state.RxFrames = 0
	m.state.TxFrames = 0
	m.state.Device = nil
	m.mu.Unlock()
	close(s.ready)
	m.broadcast(Event{T: "link.up", At: now})
}

func (m *Manager) detach(s *session) {
	m.mu.Lock()
	if m.sess == s {
		m.sess = nil
	}
	if m.link == s.link {
		m.link = nil
		m.state.Connected = false
		m.mu.Unlock()
		m.broadcast(Event{T: "link.down", At: time.Now()})
		return
	}
	m.mu.Unlock()
}

// ForceReconnect tears down the active link asynchronously so Run opens a
// fresh one. Used when the device stops answering status polls (a wedged USB
// or BLE link otherwise leaves the UI showing stale values forever).
func (m *Manager) ForceReconnect(reason string) {
	m.mu.Lock()
	s := m.sess
	if reason != "" && m.link != nil {
		m.state.LastError = reason
	}
	if s != nil {
		m.probeStale = true
	}
	m.mu.Unlock()
	if s != nil {
		go s.shutdown()
	}
}

// Connected reports whether a device link is active.
func (m *Manager) Connected() bool {
	m.mu.Lock()
	defer m.mu.Unlock()
	return m.link != nil && m.state.Connected
}

// State returns a copy of the connection state.
func (m *Manager) State() State {
	m.mu.Lock()
	defer m.mu.Unlock()
	st := m.state
	if st.Connected && m.probeStale && st.RxFrames == 0 {
		// Link was re-opened after the device went silent; wait for the first
		// frame before claiming the device is online again.
		st.Connected = false
		st.Device = nil
	}
	if m.state.Device != nil && st.Connected {
		st.Device = make(map[string]any, len(m.state.Device))
		for k, v := range m.state.Device {
			st.Device[k] = v
		}
	}
	return st
}

// Subscribe returns a channel of device events.
func (m *Manager) Subscribe() (<-chan Event, func()) {
	ch := make(chan Event, 32)
	m.mu.Lock()
	m.subs[ch] = struct{}{}
	m.mu.Unlock()
	return ch, func() {
		m.mu.Lock()
		delete(m.subs, ch)
		m.mu.Unlock()
	}
}

func (m *Manager) broadcast(ev Event) {
	m.mu.Lock()
	for ch := range m.subs {
		select {
		case ch <- ev:
		default:
		}
	}
	m.mu.Unlock()
}

func (m *Manager) handleFrame(link Link, f protocol.Frame) {
	if f.Type != protocol.FrameJSON {
		return
	}
	msg, err := decodeJSON(f.Payload)
	if err != nil {
		return
	}
	t, _ := msg["t"].(string)
	switch t {
	case "getdata":
		m.mu.Lock()
		fn := m.dataFn
		m.mu.Unlock()
		if fn != nil {
			if body := buildDataMessage(fn()); len(body) > 0 {
				go func() { _ = m.sendFrame(protocol.FrameJSON, body) }()
			}
		}
		return
	case "evt", "hello", "status", "pong", "ack", "nack", "config.applied", "config.current", "asset.list", "asset.end":
	default:
		// unknown message types are still forwarded to subscribers
	}
	m.mu.Lock()
	for i, w := range m.waiters {
		if w.match != nil && w.match(msg) {
			select {
			case w.ch <- msg:
			default:
			}
			m.waiters = append(m.waiters[:i], m.waiters[i+1:]...)
			break
		}
	}
	// cache the latest status snapshot for the UI
	if t == "status" || t == "hello" {
		dev := make(map[string]any)
		if m.state.Device != nil {
			for k, v := range m.state.Device {
				dev[k] = v
			}
		}
		for k, v := range msg {
			dev[k] = v
		}
		m.state.Device = dev
	} else if t == "evt" && m.state.Device != nil {
		switch k, _ := msg["k"].(string); k {
		case "page":
			if n, ok := msg["page"]; ok {
				m.state.Device["page"] = n
			}
		case "brightness":
			if v, ok := msg["value"]; ok {
				m.state.Device["brightness"] = v
			}
		case "screen":
			if v, ok := msg["on"]; ok {
				m.state.Device["screen"] = v
			}
		}
	}
	m.mu.Unlock()
	m.broadcast(Event{T: t, Data: msg, At: time.Now()})
}

func (m *Manager) sendFrame(typ uint8, payload []byte) error {
	m.mu.Lock()
	link := m.link
	seq := m.seq & 0x7F
	m.seq++
	if link != nil {
		m.state.TxFrames++
	}
	m.mu.Unlock()
	if link == nil {
		return ErrNotConnected
	}
	frame, err := protocol.Encode(typ, seq, payload)
	if err != nil {
		return err
	}
	// A wedged USB CDC endpoint makes WriteFile block indefinitely. Run the
	// write in a goroutine and tear the link down when it does not finish, so
	// request timeouts and the UI stay honest.
	done := make(chan error, 1)
	go func() { done <- link.SendFrame(frame) }()
	select {
	case err := <-done:
		return err
	case <-time.After(1500 * time.Millisecond):
		go m.ForceReconnect("发送超时，设备无响应")
		return errors.New("设备写入超时")
	}
}

// Send marshals msg and sends it as a JSON frame (fire and forget).
func (m *Manager) Send(msg map[string]any) error {
	body, err := marshalJSON(msg)
	if err != nil {
		return err
	}
	if len(body) > protocol.MaxPayload {
		return ErrTooLarge
	}
	return m.sendFrame(protocol.FrameJSON, body)
}

func (m *Manager) removeWaiter(target *waiter) {
	m.mu.Lock()
	for i, w := range m.waiters {
		if w == target {
			m.waiters = append(m.waiters[:i], m.waiters[i+1:]...)
			break
		}
	}
	m.mu.Unlock()
}

// requestPayloadRaw sends a payload and waits for a matching reply. A zero
// timeout means "request only" (immediately returns nil after sending).
func (m *Manager) requestPayloadRaw(ctx context.Context, typ uint8, payload []byte,
	match func(map[string]any) bool, timeout time.Duration) (map[string]any, error) {
	if timeout == 0 {
		return nil, m.sendFrame(typ, payload)
	}
	w := &waiter{match: match, ch: make(chan map[string]any, 1)}
	m.mu.Lock()
	if m.link == nil {
		m.mu.Unlock()
		return nil, ErrNotConnected
	}
	m.waiters = append(m.waiters, w)
	m.mu.Unlock()
	defer m.removeWaiter(w)
	if err := m.sendFrame(typ, payload); err != nil {
		return nil, err
	}
	timer := time.NewTimer(timeout)
	defer timer.Stop()
	select {
	case resp := <-w.ch:
		if t, _ := resp["t"].(string); t == "nack" {
			ref, _ := resp["ref"].(string)
			code, _ := resp["code"].(string)
			return resp, &NackError{Ref: ref, Code: code}
		}
		return resp, nil
	case <-ctx.Done():
		return nil, ctx.Err()
	case <-timer.C:
		return nil, ErrTimeout
	}
}

// Request sends msg and waits for a reply matching match.
func (m *Manager) Request(ctx context.Context, msg map[string]any, match func(map[string]any) bool) (map[string]any, error) {
	body, err := marshalJSON(msg)
	if err != nil {
		return nil, err
	}
	if len(body) > protocol.MaxPayload {
		return nil, ErrTooLarge
	}
	return m.requestPayloadRaw(ctx, protocol.FrameJSON, body, match, requestTimeout)
}

// DeviceStatus returns the last status/hello snapshot pushed by the device.
func (m *Manager) DeviceStatus() map[string]any {
	m.mu.Lock()
	defer m.mu.Unlock()
	if m.state.Device == nil {
		return nil
	}
	out := make(map[string]any, len(m.state.Device))
	for k, v := range m.state.Device {
		out[k] = v
	}
	return out
}

// UpdateDeviceStatus merges values into the cached status map.
func (m *Manager) UpdateDeviceStatus(vals map[string]any) {
	m.mu.Lock()
	if m.state.Device == nil {
		m.state.Device = map[string]any{}
	}
	for k, v := range vals {
		m.state.Device[k] = v
	}
	m.mu.Unlock()
}

// CurrentSource returns the source of the active link or "".
func (m *Manager) CurrentSource() Source {
	m.mu.Lock()
	defer m.mu.Unlock()
	if m.link == nil {
		return ""
	}
	return m.link.Source()
}

// AssetInfo mirrors one entry of the device asset.list reply.
type AssetInfo struct {
	ID   string `json:"id"`
	W    int    `json:"w"`
	H    int    `json:"h"`
	Fmt  int    `json:"fmt"`
	Size int    `json:"size"`
	CRC  string `json:"crc,omitempty"`
}

// ApplyResult describes a successful config.acct application.
type ApplyResult struct {
	Hash  string
	Page  int
	Pages int
	Cfg   *model.Config
}
