package model

import (
	"encoding/json"
	"fmt"
	"strings"
	"testing"
)

func TestDefaultConfigValid(t *testing.T) {
	cfg := DefaultConfig()
	body, err := cfg.CanonicalJSON()
	if err != nil {
		t.Fatal(err)
	}
	if len(body) > MaxConfigBytes {
		t.Fatalf("default config %d bytes exceeds limit", len(body))
	}
	if err := cfg.Validate(); err != nil {
		t.Fatalf("default config invalid: %v", err)
	}
	if len(cfg.Pages) != 3 || len(cfg.Pages[0].Widgets) != 4 {
		t.Fatalf("unexpected default pages/widgets")
	}
	h1, _ := cfg.Hash()
	h2, _ := cfg.Hash()
	if h1 == "" || h1 != h2 || len(h1) != 16 {
		t.Fatalf("hash unstable: %q %q", h1, h2)
	}
}

func TestNormalizeAndValidate(t *testing.T) {
	raw := `{"v":1,"pages":[{"widgets":[
		{"type":"gauge","x":10,"y":10,"w":100,"h":100,"metric":"cpu.pct","style":{"variant":"arc","bgAlpha":35}},
		{"type":"text","x":10,"y":120,"w":200,"h":40,"text":"你好"},
		{"type":"sticker","x":0,"y":0,"w":64,"h":64,"asset":"a1"}
	]}]}`
	var cfg Config
	if err := json.Unmarshal([]byte(raw), &cfg); err != nil {
		t.Fatal(err)
	}
	if err := cfg.Normalize(); err != nil {
		t.Fatal(err)
	}
	if err := cfg.Validate(); err != nil {
		t.Fatalf("validate: %v", err)
	}
	if cfg.Pages[0].Widgets[0].Style.Variant != "arc" || *cfg.Pages[0].Widgets[0].Max != 100 {
		t.Fatal("defaults not applied")
	}
	if cfg.Pages[0].Widgets[1].Style.Bg != "none" || cfg.Pages[0].Widgets[0].Style.Bg != "card" {
		t.Fatal("default bg wrong")
	}
	if a := cfg.Pages[0].Widgets[0].Style.BgAlpha; a == nil || *a != 35 {
		t.Fatalf("bgAlpha not preserved: %v", a)
	}
	if cfg.Pages[0].Widgets[1].Style.BgAlpha != nil {
		t.Fatal("bgAlpha should stay unset (inherit theme) when omitted")
	}
}

func TestSafeMarginNormalize(t *testing.T) {
	raw := `{"v":1,"pages":[{"widgets":[
		{"type":"text","x":0,"y":0,"w":240,"h":60,"text":"A"},
		{"type":"text","x":236,"y":310,"w":64,"h":100,"text":"B"},
		{"type":"text","x":-50,"y":-20,"w":300,"h":400,"text":"C"}
	]}]}`
	var cfg Config
	if err := json.Unmarshal([]byte(raw), &cfg); err != nil {
		t.Fatal(err)
	}
	if err := cfg.Normalize(); err != nil {
		t.Fatal(err)
	}
	if err := cfg.Validate(); err != nil {
		t.Fatalf("normalized config should be valid: %v", err)
	}
	w := cfg.Pages[0].Widgets
	if w[0].X != SafePad || w[0].Y != SafePad || w[0].W != WidgetMaxW || w[0].H != 60 {
		t.Fatalf("edge clamp wrong: %+v", w[0])
	}
	if w[1].X != ScreenW-SafePad-64 || w[1].Y != ScreenH-SafePad-100 {
		t.Fatalf("bottom-right clamp wrong: %+v", w[1])
	}
	if w[2].X != SafePad || w[2].Y != SafePad || w[2].W != WidgetMaxW || w[2].H != WidgetMaxH {
		t.Fatalf("oversized clamp wrong: %+v", w[2])
	}
}

func TestOrientLandscape(t *testing.T) {
	raw := `{"v":1,"settings":{"orient":90},"pages":[{"widgets":[
		{"type":"text","x":236,"y":230,"w":64,"h":100,"text":"L"},
		{"type":"text","x":0,"y":0,"w":300,"h":200,"text":"M"}
	]}]}`
	var cfg Config
	if err := json.Unmarshal([]byte(raw), &cfg); err != nil {
		t.Fatal(err)
	}
	if err := cfg.Normalize(); err != nil {
		t.Fatal(err)
	}
	if err := cfg.Validate(); err != nil {
		t.Fatalf("landscape config should be valid: %v", err)
	}
	w := cfg.Pages[0].Widgets
	if w[0].X != 236 || w[0].Y != 137 {
		t.Fatalf("landscape bottom clamp wrong: %+v", w[0])
	}
	if w[1].X != SafePad || w[1].Y != SafePad || w[1].W != 300 || w[1].H != 200 {
		t.Fatalf("landscape oversized clamp wrong: %+v", w[1])
	}
	// Landscape allows widgets wider than the portrait canvas (up to 314).
	wide := DefaultConfig()
	wide.Settings.Orient = 270
	wide.Pages[0].Widgets[0].X = 12
	wide.Pages[0].Widgets[0].W = 300
	if err := wide.Normalize(); err != nil {
		t.Fatal(err)
	}
	if err := wide.Validate(); err != nil {
		t.Fatalf("landscape wide widget rejected: %v", err)
	}
	if wide.Pages[0].Widgets[0].W != 300 || wide.Pages[0].Widgets[0].X != 12 {
		t.Fatalf("wide widget was clamped unexpectedly: %+v", wide.Pages[0].Widgets[0])
	}
	// ...but the same config must stay inside the landscape right edge.
	out := DefaultConfig()
	out.Settings.Orient = 90
	w0 := out.Pages[0].Widgets[0]
	w0.X = 240
	w0.W = 102
	if err := out.Validate(); err == nil || !strings.Contains(err.Error(), "安全边距") {
		t.Fatalf("expected safe-area error, got %v", err)
	}
	// 8 pages are accepted, 9 rejected.
	eight := DefaultConfig()
	for len(eight.Pages) < MaxPages {
		eight.Pages = append(eight.Pages, Page{ID: "p" + string(rune('a'+len(eight.Pages))), Widgets: []Widget{}})
	}
	if err := eight.Validate(); err != nil {
		t.Fatalf("8 pages should be valid: %v", err)
	}
}

func TestValidationErrors(t *testing.T) {
	cases := []struct {
		name string
		mut  func(c *Config)
		want string
	}{
		{"bad widget type", func(c *Config) { c.Pages[0].Widgets[0].Type = "video" }, "不支持"},
		{"too wide", func(c *Config) { c.Pages[0].Widgets[0].W = 300 }, "宽度"},
		{"too high", func(c *Config) { c.Pages[0].Widgets[0].H = 320 }, "高度"},
		{"x before margin", func(c *Config) { c.Pages[0].Widgets[0].X = 2 }, "安全边距"},
		{"y before margin", func(c *Config) { c.Pages[0].Widgets[0].Y = 2 }, "安全边距"},
		{"right past margin", func(c *Config) { c.Pages[0].Widgets[0].X = 200 }, "安全边距"},
		{"bottom past margin", func(c *Config) { c.Pages[0].Widgets[0].Y = 280 }, "安全边距"},
		{"bad rot", func(c *Config) { c.Pages[0].Widgets[0].Rot = 181 }, "旋转"},
		{"missing metric", func(c *Config) { c.Pages[0].Widgets[0].Metric = "" }, "指标"},
		{"min ge max", func(c *Config) {
			bad := 10.0
			good := 0.0
			c.Pages[0].Widgets[0].Min = &bad
			c.Pages[0].Widgets[0].Max = &good
		}, "最大值"},
		{"bad color", func(c *Config) { c.Pages[0].Widgets[0].Style.Accent = "red" }, "格式应为 #RRGGBB"},
		{"bg alpha high", func(c *Config) { c.Pages[0].Widgets[0].Style.BgAlpha = intPtr(101) }, "背景不透明度"},
		{"bg alpha negative", func(c *Config) { c.Pages[0].Widgets[0].Style.BgAlpha = intPtr(-1) }, "背景不透明度"},
		{"bad theme", func(c *Config) { c.Theme = "nope" }, "未知主题"},
		{"empty pages", func(c *Config) { c.Pages = nil }, "页面数量"},
		{"too many pages", func(c *Config) {
			for len(c.Pages) <= MaxPages {
				c.Pages = append(c.Pages, Page{ID: "x" + string(rune('a'+len(c.Pages)))})
			}
		}, "页面数量"},
		{"bad orient", func(c *Config) { c.Settings.Orient = 45 }, "settings.orient"},
		{"sticker no asset", func(c *Config) {
			c.Pages[0].Widgets = append(c.Pages[0].Widgets, Widget{ID: "s", Type: "sticker", X: 12, Y: 12, W: 30, H: 30, Style: &Style{Size: "md", Align: "center", Bg: "none"}, Opacity: intPtr(100)})
		}, "缺少素材"},
		{"text empty", func(c *Config) {
			c.Pages[0].Widgets = append(c.Pages[0].Widgets, Widget{ID: "t", Type: "text", X: 12, Y: 12, W: 30, H: 30, Style: &Style{Size: "md", Align: "left", Bg: "none"}, Opacity: intPtr(100)})
		}, "文字或绑定指标"},
	}
	for _, tc := range cases {
		t.Run(tc.name, func(t *testing.T) {
			cfg := DefaultConfig()
			tc.mut(cfg)
			err := cfg.Validate()
			if err == nil || !strings.Contains(err.Error(), tc.want) {
				t.Fatalf("got %v, want error containing %q", err, tc.want)
			}
		})
	}
}

func minimalTextWidget(id string) Widget {
	op := 100
	return Widget{ID: id, Type: "text", X: 3, Y: 3, W: 40, H: 16, Opacity: &op, Text: "A"}
}

func TestWidgetLimits(t *testing.T) {
	build := func(pages, perPage int) *Config {
		cfg := &Config{V: 1, Name: "t", Theme: "dark-glass", Settings: DefaultSettings()}
		for pi := 0; pi < pages; pi++ {
			pg := Page{ID: fmt.Sprintf("p%d", pi), Title: "P"}
			for wi := 0; wi < perPage; wi++ {
				pg.Widgets = append(pg.Widgets, minimalTextWidget(fmt.Sprintf("w%d_%d", pi, wi)))
			}
			cfg.Pages = append(cfg.Pages, pg)
		}
		return cfg
	}
	// 16 widgets on one page and 32 in total are accepted.
	cfg := build(2, 16)
	if err := cfg.Validate(); err != nil {
		t.Fatalf("16/page and 32 total should be valid: %v", err)
	}
	// A 17th widget on one page is rejected.
	if err := build(1, 17).Validate(); err == nil || !strings.Contains(err.Error(), "每页最多 16 个") {
		t.Fatalf("17 widgets on a page: got %v", err)
	}
	// A 33rd widget across pages is rejected.
	if err := build(3, 16).Validate(); err == nil || !strings.Contains(err.Error(), "最多 32 个") {
		t.Fatalf("33 widgets in total: got %v", err)
	}
}

func intPtr(v int) *int { return &v }

func TestAssetValidation(t *testing.T) {
	a := AssetUpload{ID: "a1", W: 2, H: 2, Fmt: 0, Data: make([]byte, 8)}
	if err := a.Validate(); err != nil {
		t.Fatal(err)
	}
	if len(a.Hash()) != 8 {
		t.Fatal("hash length")
	}
	bad := AssetUpload{ID: "a1", W: 2, H: 2, Fmt: 0, Data: make([]byte, 7)}
	if bad.Validate() == nil {
		t.Fatal("expected size error")
	}
	tooBig := AssetUpload{ID: "a1", W: 161, H: 1, Fmt: 0, Data: make([]byte, 322)}
	if tooBig.Validate() == nil {
		t.Fatal("expected dim error")
	}
	evil := AssetUpload{ID: "../x", W: 1, H: 1, Fmt: 0, Data: make([]byte, 2)}
	if evil.Validate() == nil {
		t.Fatal("expected id error")
	}
}

func TestThemes(t *testing.T) {
	themes := Themes()
	if len(themes) != 4 {
		t.Fatalf("themes = %d", len(themes))
	}
	if len(Palette()) < 8 {
		t.Fatal("palette too small")
	}
	for _, th := range themes {
		for _, col := range []string{th.Tokens.Bg, th.Tokens.Card, th.Tokens.Text, th.Tokens.Muted, th.Tokens.Accent} {
			if !ValidColor(col) {
				t.Fatalf("theme %s bad colour %q", th.ID, col)
			}
		}
	}
	th := ThemeByID("neon")
	cfg := DefaultConfig()
	r := 8
	cfg.Tokens = &TokensOverride{Accent: "#123456", Radius: &r}
	tok := ResolvedTokens(cfg, th)
	if tok.Accent != "#123456" || tok.Radius != 8 || tok.Bg != th.Tokens.Bg {
		t.Fatalf("resolved tokens wrong: %+v", tok)
	}
}
