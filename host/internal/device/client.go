package device

import (
	"context"
	"crypto/sha256"
	"encoding/binary"
	"encoding/hex"
	"encoding/json"
	"errors"
	"fmt"
	"os"
	"sort"
	"time"

	"passport-dash/internal/model"
	"passport-dash/internal/protocol"
)

const (
	requestTimeout  = 10 * time.Second
	applyTimeout    = 15 * time.Second
	assetChunkBytes = 4096
)

var (
	ErrNotConnected = errors.New("设备未连接")
	ErrTimeout      = errors.New("设备响应超时")
	ErrTooLarge     = errors.New("消息超出设备接收上限")
)

// NackError is returned when the device rejects a request.
type NackError struct {
	Ref  string
	Code string
}

func (e *NackError) Error() string {
	return fmt.Sprintf("设备拒绝请求（%s: %s）", e.Ref, e.Code)
}

func decodeJSON(b []byte) (map[string]any, error) {
	var m map[string]any
	if err := json.Unmarshal(b, &m); err != nil {
		return nil, err
	}
	return m, nil
}

func marshalJSON(v any) ([]byte, error) {
	return json.Marshal(v)
}

func hostName() string {
	h, err := os.Hostname()
	if err != nil || h == "" {
		return "host"
	}
	return h
}

// buildDataMessage builds the {"t":"data"} payload, filtering values to the
// limits enforced by the firmware metric store.
func buildDataMessage(vals map[string]any) []byte {
	v := make(map[string]any, len(vals))
	keys := make([]string, 0, len(vals))
	for k := range vals {
		if len(k) == 0 || len(k) > model.MaxMetricBytes {
			continue
		}
		keys = append(keys, k)
	}
	sort.Strings(keys)
	if len(keys) > model.MaxMetrics {
		keys = keys[:model.MaxMetrics]
	}
	for _, k := range keys {
		val := vals[k]
		switch x := val.(type) {
		case string:
			v[k] = model.TrimToBytes(x, model.MaxValueStrBytes)
		case float64:
			v[k] = roundMetric(x)
		case float32:
			v[k] = roundMetric(float64(x))
		case int:
			v[k] = float64(x)
		case int64:
			v[k] = float64(x)
		case uint32:
			v[k] = float64(x)
		case bool:
			v[k] = x
		default:
			continue
		}
	}
	body, err := json.Marshal(map[string]any{"t": "data", "ts": time.Now().UnixMilli(), "v": v})
	if err != nil {
		return nil
	}
	if len(body) > protocol.MaxPayload {
		return nil
	}
	return body
}

func roundMetric(f float64) float64 {
	return float64(int64(f*10+sign(f)*0.5)) / 10
}

func sign(f float64) float64 {
	if f < 0 {
		return -1
	}
	return 1
}

func replyMatcher(okType, ref string) func(map[string]any) bool {
	return func(msg map[string]any) bool {
		t, _ := msg["t"].(string)
		if t == okType {
			return true
		}
		if t == "nack" {
			r, _ := msg["ref"].(string)
			return r == ref
		}
		return false
	}
}

// Hello performs the protocol handshake. Opening the USB Serial/JTAG port
// resets the chip, so the first frames after link-up are sent while the device
// is still booting; retry with short attempts until ctx expires.
func (m *Manager) Hello(ctx context.Context) (map[string]any, error) {
	m.txMu.Lock()
	defer m.txMu.Unlock()
	msg := map[string]any{"t": "hello", "v": 1, "proto": 1, "host": hostName()}
	match := replyMatcher("hello", "hello")
	for {
		attemptCtx, cancel := context.WithTimeout(ctx, 600*time.Millisecond)
		resp, err := m.Request(attemptCtx, msg, match)
		cancel()
		if err == nil {
			return resp, nil
		}
		if ctx.Err() != nil {
			return nil, ctx.Err()
		}
		retryable := errors.Is(err, ErrTimeout) || errors.Is(err, context.DeadlineExceeded) || errors.Is(err, context.Canceled)
		if !retryable {
			return nil, err
		}
		select {
		case <-ctx.Done():
			return nil, ctx.Err()
		case <-time.After(250 * time.Millisecond):
		}
	}
}

// GetStatus fetches the device status and caches it for the UI.
func (m *Manager) GetStatus(ctx context.Context) (map[string]any, error) {
	m.txMu.Lock()
	defer m.txMu.Unlock()
	resp, err := m.Request(ctx, map[string]any{"t": "getstatus"}, replyMatcher("status", "getstatus"))
	if err != nil {
		return nil, err
	}
	m.UpdateDeviceStatus(resp)
	return resp, nil
}

// Ping measures the request round trip time.
func (m *Manager) Ping(ctx context.Context) (time.Duration, error) {
	m.txMu.Lock()
	defer m.txMu.Unlock()
	ts := time.Now().UnixMilli()
	resp, err := m.Request(ctx, map[string]any{"t": "ping", "ts": ts}, replyMatcher("pong", "ping"))
	if err != nil {
		return 0, err
	}
	if v, ok := resp["ts"].(float64); ok && int64(v) > 0 {
		return time.Duration(time.Now().UnixMilli()-int64(v)) * time.Millisecond, nil
	}
	return 0, nil
}

// GetConfig reads the configuration stored on the device.
func (m *Manager) GetConfig(ctx context.Context) (*model.Config, string, error) {
	m.txMu.Lock()
	defer m.txMu.Unlock()
	resp, err := m.Request(ctx, map[string]any{"t": "getconfig"}, replyMatcher("config.current", "getconfig"))
	if err != nil {
		return nil, "", err
	}
	raw, err := json.Marshal(resp["cfg"])
	if err != nil {
		return nil, "", fmt.Errorf("设备配置序列化失败: %w", err)
	}
	var cfg model.Config
	if err := json.Unmarshal(raw, &cfg); err != nil {
		return nil, "", fmt.Errorf("设备配置解析失败: %w", err)
	}
	if err := cfg.Normalize(); err != nil {
		return nil, "", err
	}
	hash, _ := resp["hash"].(string)
	return &cfg, hash, nil
}

// ApplyConfig validates cfg and pushes it; succeeds only after the device echoes
// the same content hash in config.applied.
func (m *Manager) ApplyConfig(ctx context.Context, cfg *model.Config) (*ApplyResult, error) {
	if err := cfg.Normalize(); err != nil {
		return nil, err
	}
	if err := cfg.Validate(); err != nil {
		return nil, err
	}
	body, err := cfg.CanonicalJSON()
	if err != nil {
		return nil, err
	}
	sum := sha256.Sum256(body)
	hash := hex.EncodeToString(sum[:8])

	payload := make([]byte, 0, len(body)+64)
	payload = append(payload, `{"t":"config","hash":"`...)
	payload = append(payload, hash...)
	payload = append(payload, `","cfg":`...)
	payload = append(payload, body...)
	payload = append(payload, '}')
	if len(payload) > protocol.MaxPayload {
		return nil, ErrTooLarge
	}

	m.txMu.Lock()
	defer m.txMu.Unlock()
	resp, err := m.requestPayloadRaw(ctx, protocol.FrameJSON, payload, func(msg map[string]any) bool {
		t, _ := msg["t"].(string)
		if t == "config.applied" {
			return true
		}
		if t == "nack" {
			r, _ := msg["ref"].(string)
			return r == "config"
		}
		return false
	}, applyTimeout)
	if err != nil {
		return nil, err
	}
	got, _ := resp["hash"].(string)
	if got != hash {
		return nil, fmt.Errorf("设备回显校验码不一致（设备 %q，主机 %q）", got, hash)
	}
	res := &ApplyResult{Hash: hash, Cfg: cfg}
	if f, ok := resp["page"].(float64); ok {
		res.Page = int(f)
	}
	if f, ok := resp["pages"].(float64); ok {
		res.Pages = int(f)
	}
	m.UpdateDeviceStatus(map[string]any{"hash": hash, "page": res.Page, "pages": res.Pages})
	return res, nil
}

// SetPage asks the device to switch pages immediately.
func (m *Manager) SetPage(ctx context.Context, n int) error {
	m.txMu.Lock()
	defer m.txMu.Unlock()
	_, err := m.Request(ctx, map[string]any{"t": "page", "n": n}, replyMatcher("ack", "page"))
	if err != nil {
		return err
	}
	m.UpdateDeviceStatus(map[string]any{"page": n})
	return nil
}

// UploadAsset streams a sticker bitmap to the device and commits it.
func (m *Manager) UploadAsset(ctx context.Context, up *model.AssetUpload, progress func(sent, total int)) error {
	if err := up.Validate(); err != nil {
		return err
	}
	m.txMu.Lock()
	defer m.txMu.Unlock()

	_, err := m.Request(ctx, map[string]any{
		"t": "asset.begin", "id": up.ID, "w": up.W, "h": up.H, "fmt": up.Fmt, "size": len(up.Data),
	}, replyMatcher("ack", "asset.begin"))
	if err != nil {
		return err
	}
	abort := func() {
		actx, cancel := context.WithTimeout(context.Background(), 3*time.Second)
		defer cancel()
		_, _ = m.Request(actx, map[string]any{"t": "asset.abort"}, replyMatcher("ack", "asset.abort"))
	}
	for off := 0; off < len(up.Data); off += assetChunkBytes {
		end := off + assetChunkBytes
		if end > len(up.Data) {
			end = len(up.Data)
		}
		payload := make([]byte, 4+(end-off))
		binary.LittleEndian.PutUint32(payload[:4], uint32(off))
		copy(payload[4:], up.Data[off:end])
		if err := m.sendFrame(protocol.FrameAssetData, payload); err != nil {
			abort()
			return err
		}
		if progress != nil {
			progress(end, len(up.Data))
		}
	}
	resp, err := m.Request(ctx, map[string]any{"t": "asset.end", "id": up.ID, "crc": up.Hash()},
		replyMatcher("asset.end", "asset.end"))
	if err != nil {
		return err
	}
	if crc, _ := resp["crc"].(string); crc != up.Hash() {
		return fmt.Errorf("贴图校验失败（设备 %q，主机 %q）", crc, up.Hash())
	}
	return nil
}

// ListAssets returns the sticker metadata stored on the device.
func (m *Manager) ListAssets(ctx context.Context) ([]AssetInfo, error) {
	m.txMu.Lock()
	defer m.txMu.Unlock()
	resp, err := m.Request(ctx, map[string]any{"t": "asset.list"}, replyMatcher("asset.list", "asset.list"))
	if err != nil {
		return nil, err
	}
	items, _ := resp["items"].([]any)
	out := make([]AssetInfo, 0, len(items))
	for _, it := range items {
		mm, ok := it.(map[string]any)
		if !ok {
			continue
		}
		var a AssetInfo
		a.ID, _ = mm["id"].(string)
		if f, ok := mm["w"].(float64); ok {
			a.W = int(f)
		}
		if f, ok := mm["h"].(float64); ok {
			a.H = int(f)
		}
		if f, ok := mm["fmt"].(float64); ok {
			a.Fmt = int(f)
		}
		if f, ok := mm["size"].(float64); ok {
			a.Size = int(f)
		}
		a.CRC, _ = mm["crc"].(string)
		out = append(out, a)
	}
	return out, nil
}

// ClearAssets removes every sticker from the device.
func (m *Manager) ClearAssets(ctx context.Context) error {
	m.txMu.Lock()
	defer m.txMu.Unlock()
	_, err := m.Request(ctx, map[string]any{"t": "asset.clear"}, replyMatcher("ack", "asset.clear"))
	return err
}

// PushData sends a fully built data message with the given metric values.
func (m *Manager) PushData(vals map[string]any) error {
	body := buildDataMessage(vals)
	if len(body) == 0 {
		return ErrTooLarge
	}
	return m.sendFrame(protocol.FrameJSON, body)
}
