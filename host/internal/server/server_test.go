package server

import (
	"bytes"
	"encoding/base64"
	"encoding/json"
	"image"
	"image/color"
	"image/png"
	"io"
	"net/http"
	"net/http/httptest"
	"strings"
	"testing"

	"passport-dash/internal/device"
	"passport-dash/internal/metrics"
	"passport-dash/internal/model"
	"passport-dash/internal/store"
)

type testEnv struct {
	t   *testing.T
	srv *Server
	ts  *httptest.Server
}

func newTestEnv(t *testing.T) *testEnv {
	t.Helper()
	st, err := store.Open(t.TempDir())
	if err != nil {
		t.Fatalf("store: %v", err)
	}
	srv, err := New(Options{
		Store:          st,
		Metrics:        metrics.New(nil),
		Manager:        device.NewManager(nil),
		Version:        "test",
		SerialOverride: "off",
		BLEOverride:    "off",
	})
	if err != nil {
		t.Fatalf("server: %v", err)
	}
	ts := httptest.NewServer(srv.Handler())
	t.Cleanup(ts.Close)
	return &testEnv{t: t, srv: srv, ts: ts}
}

func (e *testEnv) do(method, path string, body any) (int, []byte) {
	e.t.Helper()
	var rd io.Reader
	if body != nil {
		switch b := body.(type) {
		case []byte:
			rd = bytes.NewReader(b)
		case string:
			rd = strings.NewReader(b)
		default:
			raw, err := json.Marshal(body)
			if err != nil {
				e.t.Fatalf("marshal body: %v", err)
			}
			rd = bytes.NewReader(raw)
		}
	}
	req, err := http.NewRequest(method, e.ts.URL+path, rd)
	if err != nil {
		e.t.Fatalf("request: %v", err)
	}
	if body != nil {
		req.Header.Set("Content-Type", "application/json")
	}
	resp, err := http.DefaultClient.Do(req)
	if err != nil {
		e.t.Fatalf("%s %s: %v", method, path, err)
	}
	defer resp.Body.Close()
	data, _ := io.ReadAll(resp.Body)
	return resp.StatusCode, data
}

func decodeMap(t *testing.T, data []byte) map[string]any {
	t.Helper()
	var m map[string]any
	if err := json.Unmarshal(data, &m); err != nil {
		t.Fatalf("invalid json %q: %v", string(data), err)
	}
	return m
}

func TestStaticAndState(t *testing.T) {
	e := newTestEnv(t)
	code, body := e.do("GET", "/", nil)
	if code != 200 || !strings.Contains(string(body), "Passport Dashboard") {
		t.Fatalf("index: %d %q", code, string(body[:min(len(body), 80)]))
	}
	code, body = e.do("GET", "/api/state", nil)
	if code != 200 {
		t.Fatalf("state status %d", code)
	}
	m := decodeMap(t, body)
	if m["ok"] != true {
		t.Fatalf("state ok=false: %s", body)
	}
	if th, _ := m["themes"].([]any); len(th) != 4 {
		t.Fatalf("themes = %v", m["themes"])
	}
	if cat, _ := m["catalog"].([]any); len(cat) < 10 {
		t.Fatalf("catalog too small: %d", len(cat))
	}
	draft, _ := m["draft"].(map[string]any)
	if draft == nil {
		t.Fatal("draft missing")
	}
	meta, _ := m["draftMeta"].(map[string]any)
	if errs, ok := meta["errors"].([]any); ok && len(errs) > 0 {
		t.Fatalf("default draft invalid: %v", errs)
	}
	if !strings.HasPrefix(meta["hash"].(string), "") || len(meta["hash"].(string)) != 16 {
		t.Fatalf("unexpected hash %v", meta["hash"])
	}
	dev, _ := m["device"].(map[string]any)
	if dev["connected"] != false {
		t.Fatalf("expected disconnected state")
	}
}

func TestDraftAndApplyOffline(t *testing.T) {
	e := newTestEnv(t)
	cfg := model.DefaultConfig()
	cfg.Name = "测试草稿"

	code, body := e.do("PUT", "/api/draft", map[string]any{"config": cfg})
	if code != 200 {
		t.Fatalf("draft put: %d %s", code, body)
	}
	m := decodeMap(t, body)
	meta := m["meta"].(map[string]any)
	if _, hasErr := meta["errors"]; hasErr {
		t.Fatalf("valid draft reported errors: %v", meta["errors"])
	}
	goodHash := meta["hash"].(string)
	if goodHash == "" || len(goodHash) != 16 {
		t.Fatalf("hash = %q", goodHash)
	}

	// Invalid colour: draft still saved, meta reports the error.
	bad := model.DefaultConfig()
	bad.Pages[0].Widgets[0].Style.Accent = "#12"
	code, body = e.do("PUT", "/api/draft", map[string]any{"config": bad})
	if code != 200 {
		t.Fatalf("draft invalid put: %d", code)
	}
	m = decodeMap(t, body)
	meta = m["meta"].(map[string]any)
	errs, _ := meta["errors"].([]any)
	if len(errs) == 0 || !strings.Contains(errs[0].(string), "RRGGBB") {
		t.Fatalf("expected colour error, got %v", meta)
	}

	// Apply with body config: validation failure -> 400 before the link check.
	code, body = e.do("POST", "/api/apply", map[string]any{"config": bad})
	if code != 400 || !strings.Contains(string(body), "RRGGBB") {
		t.Fatalf("apply invalid: %d %s", code, body)
	}
	// Apply valid config while offline -> 409.
	code, body = e.do("POST", "/api/apply", map[string]any{"config": cfg})
	if code != 409 || !strings.Contains(string(body), "设备未连接") {
		t.Fatalf("apply offline: %d %s", code, body)
	}
	// Apply using stored draft (empty object) -> also 409, draft must be valid first.
	code, _ = e.do("PUT", "/api/draft", map[string]any{"config": cfg})
	if code != 200 {
		t.Fatalf("restore draft: %d", code)
	}
	code, body = e.do("POST", "/api/apply", map[string]any{})
	if code != 409 {
		t.Fatalf("apply stored draft offline: %d %s", code, body)
	}
	// Empty draft body -> 400.
	code, _ = e.do("PUT", "/api/draft", map[string]any{})
	if code != 400 {
		t.Fatalf("empty draft body: %d", code)
	}
	// Malformed JSON -> 400.
	code, _ = e.do("PUT", "/api/draft", "{not json")
	if code != 400 {
		t.Fatalf("malformed json: %d", code)
	}
	// Read draft back.
	code, body = e.do("GET", "/api/draft", nil)
	if code != 200 {
		t.Fatalf("get draft: %d", code)
	}
	m = decodeMap(t, body)
	if m["draft"].(map[string]any)["name"] != "测试草稿" {
		t.Fatalf("draft name = %v", m["draft"].(map[string]any)["name"])
	}

	for _, tc := range []struct {
		method, path string
		body         any
	}{
		{"POST", "/api/read", nil},
		{"POST", "/api/page", map[string]any{"n": 1}},
		{"POST", "/api/ping", nil},
	} {
		code, body = e.do(tc.method, tc.path, tc.body)
		if code != 409 || !strings.Contains(string(body), "设备未连接") {
			t.Errorf("%s %s offline: %d %s", tc.method, tc.path, code, body)
		}
	}
}

func TestScenesAPI(t *testing.T) {
	e := newTestEnv(t)
	code, _ := e.do("PUT", "/api/scenes", map[string]any{"rules": []map[string]any{
		{"name": "", "match": "all", "conditions": []map[string]any{{"metric": "gpu.pct", "op": "gt", "value": 80}}},
	}})
	if code != 400 {
		t.Fatalf("invalid rule accepted: %d", code)
	}
	code, body := e.do("PUT", "/api/scenes", map[string]any{"rules": []map[string]any{
		{"name": "GPU 高负载", "enabled": true, "conditions": []map[string]any{{"metric": "gpu.pct", "op": "gt", "value": 80}}, "page": 1, "holdSec": 10},
	}})
	if code != 200 {
		t.Fatalf("save rules: %d %s", code, body)
	}
	m := decodeMap(t, body)
	rules := m["rules"].([]any)
	if len(rules) != 1 {
		t.Fatalf("rules = %v", rules)
	}
	r := rules[0].(map[string]any)
	if r["id"] == "" || r["match"] != "all" || r["holdSec"].(float64) != 10 {
		t.Fatalf("rule not normalised: %v", r)
	}
	code, body = e.do("GET", "/api/scenes", nil)
	if code != 200 {
		t.Fatalf("get scenes: %d", code)
	}
	if got := len(decodeMap(t, body)["rules"].([]any)); got != 1 {
		t.Fatalf("stored rules = %d", got)
	}
}

func TestSettingsAPI(t *testing.T) {
	e := newTestEnv(t)
	code, _ := e.do("PUT", "/api/settings", map[string]any{"dataHz": 50})
	if code != 400 {
		t.Fatalf("out-of-range hz accepted: %d", code)
	}
	code, _ = e.do("PUT", "/api/settings", map[string]any{"serialPort": "bad port!"})
	if code != 400 {
		t.Fatalf("bad port name accepted: %d", code)
	}
	code, body := e.do("PUT", "/api/settings", map[string]any{"dataHz": 3.5, "serialPort": "off", "ble": false})
	if code != 200 {
		t.Fatalf("save settings: %d %s", code, body)
	}
	m := decodeMap(t, body)
	set := m["settings"].(map[string]any)
	if set["dataHz"].(float64) != 3.5 || set["serialPort"] != "off" || set["ble"] != false {
		t.Fatalf("settings = %v", set)
	}
	// Persisted in /api/state as well.
	_, body = e.do("GET", "/api/state", nil)
	st := decodeMap(t, body)["settings"].(map[string]any)
	if st["serialPort"] != "off" || st["ble"] != false {
		t.Fatalf("state settings = %v", st)
	}
}

func testPNG(t *testing.T, w, h int, alpha uint8) []byte {
	t.Helper()
	img := image.NewNRGBA(image.Rect(0, 0, w, h))
	for y := 0; y < h; y++ {
		for x := 0; x < w; x++ {
			img.SetNRGBA(x, y, color.NRGBA{R: 255, G: 64, B: 32, A: alpha})
		}
	}
	var buf bytes.Buffer
	if err := png.Encode(&buf, img); err != nil {
		t.Fatalf("png: %v", err)
	}
	return buf.Bytes()
}

func TestAssetsAPI(t *testing.T) {
	e := newTestEnv(t)
	raw := testPNG(t, 32, 24, 200)
	dataURL := "data:image/png;base64," + base64.StdEncoding.EncodeToString(raw)
	code, body := e.do("POST", "/api/assets", map[string]any{"id": "heart", "data": dataURL, "maxDim": 160, "push": false})
	if code != 200 {
		t.Fatalf("upload: %d %s", code, body)
	}
	m := decodeMap(t, body)
	asset := m["asset"].(map[string]any)
	if asset["id"] != "heart" || asset["w"].(float64) != 32 || asset["h"].(float64) != 24 || asset["fmt"].(float64) != 1 {
		t.Fatalf("asset = %v", asset)
	}
	if asset["size"].(float64) != 32*24*3 {
		t.Fatalf("asset size = %v", asset["size"])
	}
	if m["uploaded"] != false {
		t.Fatalf("uploaded flag should be false offline")
	}
	// Preview PNG.
	code, body = e.do("GET", "/api/assets/heart", nil)
	if code != 200 || len(body) < 8 || string(body[1:4]) != "PNG" {
		t.Fatalf("preview: %d len=%d", code, len(body))
	}
	// Auto id and maxDim downscale.
	code, body = e.do("POST", "/api/assets", map[string]any{"data": dataURL, "maxDim": 16, "push": false})
	if code != 200 {
		t.Fatalf("auto id upload: %d %s", code, body)
	}
	a2 := decodeMap(t, body)["asset"].(map[string]any)
	if !strings.HasPrefix(a2["id"].(string), "s") || a2["w"].(float64) != 16 || a2["h"].(float64) != 12 {
		t.Fatalf("auto asset = %v", a2)
	}
	// Invalid uploads.
	for _, bad := range []map[string]any{
		{"data": "not-base64"},
		{"id": "bad id!", "data": dataURL, "push": false},
		{},
	} {
		code, _ = e.do("POST", "/api/assets", bad)
		if code != 400 {
			t.Errorf("bad upload %v accepted with %d", bad, code)
		}
	}
	// Push while offline -> 409.
	code, body = e.do("POST", "/api/assets/heart/push", map[string]any{})
	if code != 409 {
		t.Fatalf("push offline: %d %s", code, body)
	}
	// List shows two host assets.
	code, body = e.do("GET", "/api/assets", nil)
	if code != 200 {
		t.Fatalf("list assets: %d", code)
	}
	if got := len(decodeMap(t, body)["assets"].([]any)); got != 2 {
		t.Fatalf("assets count = %d", got)
	}
	// Delete preview for per-asset call should fail for unknown id.
	code, _ = e.do("GET", "/api/assets/nope", nil)
	if code != 404 {
		t.Fatalf("missing asset: %d", code)
	}
	code, body = e.do("DELETE", "/api/assets/heart", nil)
	if code != 200 {
		t.Fatalf("delete asset: %d %s", code, body)
	}
	code, _ = e.do("GET", "/api/assets/heart", nil)
	if code != 404 {
		t.Fatalf("deleted asset still served: %d", code)
	}
	code, body = e.do("GET", "/api/assets", nil)
	if code != 200 || len(decodeMap(t, body)["assets"].([]any)) != 1 {
		t.Fatalf("asset not removed from list: %s", body)
	}
}

func TestUnknownAPINotFound(t *testing.T) {
	e := newTestEnv(t)
	code, _ := e.do("GET", "/api/nope", nil)
	if code != 404 {
		t.Fatalf("unknown api: %d", code)
	}
}
