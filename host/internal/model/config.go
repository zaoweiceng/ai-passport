// Package model defines the dashboard configuration schema shared with the device,
// including normalization, validation, theme tokens and asset constraints.
package model

import (
	"crypto/sha256"
	"encoding/hex"
	"encoding/json"
	"errors"
	"fmt"
	"hash/crc32"
	"regexp"
	"strings"
	"unicode/utf8"

	"passport-dash/config"
)

const (
	ScreenW          = 240
	ScreenH          = 320
	SafePad          = 3 // blank margin kept on every screen edge
	WidgetMaxW       = ScreenW - 2*SafePad
	WidgetMaxH       = ScreenH - 2*SafePad
	MaxConfigBytes   = 5120
	MaxPages         = 8
	MaxWidgetsPage   = 16
	MaxWidgetsTotal  = 32
	MaxAssets        = 8
	MaxAssetDim      = 160
	MaxAssetBytes    = 65472
	MaxTextBytes     = 96
	MaxLabelBytes    = 24
	MaxUnitBytes     = 7
	MaxMetricBytes   = 23
	MaxTitleBytes    = 24
	MaxNameBytes     = 24
	MaxValueStrBytes = 47
	MaxMetrics       = 32
)

// ---------- theme ----------

type ThemeTokens struct {
	Bg        string `json:"bg"`
	Card      string `json:"card"`
	Text      string `json:"text"`
	Muted     string `json:"muted"`
	Accent    string `json:"accent"`
	Radius    int    `json:"radius"`
	Border    int    `json:"border"`
	CardAlpha int    `json:"cardAlpha"`
}

type Theme struct {
	ID     string      `json:"id"`
	Name   string      `json:"name"`
	Tokens ThemeTokens `json:"tokens"`
}

type themeFile struct {
	Version int      `json:"version"`
	Themes  []Theme  `json:"themes"`
	Palette []string `json:"palette"`
}

func loadThemeFile() (*themeFile, error) {
	var tf themeFile
	if err := json.Unmarshal(configdata.ThemesJSON, &tf); err != nil {
		return nil, fmt.Errorf("themes.json 解析失败: %w", err)
	}
	if len(tf.Themes) == 0 {
		return nil, errors.New("themes.json 中没有主题")
	}
	return &tf, nil
}

// Themes returns the built-in themes.
func Themes() []Theme {
	tf, err := loadThemeFile()
	if err != nil {
		return nil
	}
	return tf.Themes
}

// Palette returns the suggested accent colour palette.
func Palette() []string {
	tf, err := loadThemeFile()
	if err != nil {
		return nil
	}
	return tf.Palette
}

// ThemeByID finds a built-in theme; unknown IDs fall back to the first theme.
func ThemeByID(id string) Theme {
	tf, err := loadThemeFile()
	if err != nil {
		return Theme{ID: "dark-glass", Name: "深空玻璃"}
	}
	for _, t := range tf.Themes {
		if t.ID == id {
			return t
		}
	}
	return tf.Themes[0]
}

// ResolvedTokens merges theme tokens with per-config overrides.
func ResolvedTokens(cfg *Config, theme Theme) ThemeTokens {
	tok := theme.Tokens
	if cfg == nil || cfg.Tokens == nil {
		return tok
	}
	o := cfg.Tokens
	if o.Bg != "" {
		tok.Bg = o.Bg
	}
	if o.Card != "" {
		tok.Card = o.Card
	}
	if o.Text != "" {
		tok.Text = o.Text
	}
	if o.Muted != "" {
		tok.Muted = o.Muted
	}
	if o.Accent != "" {
		tok.Accent = o.Accent
	}
	if o.Radius != nil {
		tok.Radius = *o.Radius
	}
	if o.Border != nil {
		tok.Border = *o.Border
	}
	if o.CardAlpha != nil {
		tok.CardAlpha = *o.CardAlpha
	}
	return tok
}

// ---------- config ----------

type TokensOverride struct {
	Bg        string `json:"bg,omitempty"`
	Card      string `json:"card,omitempty"`
	Text      string `json:"text,omitempty"`
	Muted     string `json:"muted,omitempty"`
	Accent    string `json:"accent,omitempty"`
	Radius    *int   `json:"radius,omitempty"`
	Border    *int   `json:"border,omitempty"`
	CardAlpha *int   `json:"cardAlpha,omitempty"`
}

type Settings struct {
	RotateSec      int  `json:"rotateSec"`
	ManualPauseSec int  `json:"manualPauseSec"`
	DimSec         int  `json:"dimSec"`
	OffSec         int  `json:"offSec"`
	WakeOnData     bool `json:"wakeOnData"`
	Chrome         bool `json:"chrome"`
	Orient         int  `json:"orient,omitempty"` // logical screen rotation: 0/90/180/270 clockwise
}

func DefaultSettings() Settings {
	return Settings{RotateSec: 0, ManualPauseSec: 20, DimSec: 30, OffSec: 60, WakeOnData: true, Chrome: true}
}

// screenSize returns the logical canvas size for the configured orientation
// (90 and 270 degrees are landscape 320x240).
func (c *Config) screenSize() (int, int) {
	if c.Settings.Orient == 90 || c.Settings.Orient == 270 {
		return ScreenH, ScreenW
	}
	return ScreenW, ScreenH
}

type Style struct {
	Accent  string `json:"accent,omitempty"`
	Color   string `json:"color,omitempty"`
	Size    string `json:"size,omitempty"`
	Variant string `json:"variant,omitempty"`
	Align   string `json:"align,omitempty"`
	Bg      string `json:"bg,omitempty"`
	BgAlpha *int   `json:"bgAlpha,omitempty"`
}

type Widget struct {
	ID      string   `json:"id"`
	Type    string   `json:"type"`
	X       int      `json:"x"`
	Y       int      `json:"y"`
	W       int      `json:"w"`
	H       int      `json:"h"`
	Rot     int      `json:"rot"`
	Z       int      `json:"z"`
	Opacity *int     `json:"opacity,omitempty"`
	Metric  string   `json:"metric,omitempty"`
	Label   string   `json:"label,omitempty"`
	Unit    string   `json:"unit,omitempty"`
	Min     *float64 `json:"min,omitempty"`
	Max     *float64 `json:"max,omitempty"`
	Text    string   `json:"text,omitempty"`
	Asset   string   `json:"asset,omitempty"`
	Style   *Style   `json:"style,omitempty"`
}

type Page struct {
	ID      string   `json:"id"`
	Title   string   `json:"title"`
	Widgets []Widget `json:"widgets"`
}

type Config struct {
	V        int             `json:"v"`
	Name     string          `json:"name"`
	Theme    string          `json:"theme"`
	Tokens   *TokensOverride `json:"tokens,omitempty"`
	Settings Settings        `json:"settings"`
	Pages    []Page          `json:"pages"`
}

// DefaultConfig returns the bundled default dashboard.
func DefaultConfig() *Config {
	var cfg Config
	if err := json.Unmarshal(configdata.DefaultConfigJSON, &cfg); err != nil {
		// The bundled file is tested; return a minimal safe fallback.
		return &Config{V: 1, Name: "默认仪表盘", Theme: "dark-glass", Settings: DefaultSettings(),
			Pages: []Page{{ID: "p0", Title: "仪表盘", Widgets: []Widget{}}}}
	}
	_ = cfg.Normalize()
	return &cfg
}

var (
	hexColorRe = regexp.MustCompile(`^#[0-9a-fA-F]{6}$`)
	idRe       = regexp.MustCompile(`^[A-Za-z0-9_-]{1,15}$`)
	assetIDRe  = regexp.MustCompile(`^[A-Za-z0-9_-]{1,11}$`)
)

func ValidColor(s string) bool { return hexColorRe.MatchString(s) }

func ValidAssetID(s string) bool { return assetIDRe.MatchString(s) }

// ValidWidgetType reports whether t is a known widget type.
func ValidWidgetType(t string) bool {
	switch t {
	case "gauge", "bar", "stat", "text", "spark", "clock", "sticker":
		return true
	}
	return false
}

func defaultVariant(typ string) string {
	switch typ {
	case "gauge":
		return "ring"
	case "bar":
		return "smooth"
	case "spark":
		return "line"
	}
	return ""
}

func defaultBg(typ string) string {
	switch typ {
	case "text", "sticker":
		return "none"
	}
	return "card"
}

// Normalize fills defaults and clamps derived values so the serialized config is
// deterministic and accepted by the device. It does not report user errors.
func (c *Config) Normalize() error {
	if c.V == 0 {
		c.V = 1
	}
	if c.Theme == "" {
		c.Theme = "dark-glass"
	}
	if c.Name == "" {
		c.Name = "我的仪表盘"
	}
	c.Name = truncateUTF8(c.Name, MaxNameBytes)
	sw, sh := c.screenSize()
	maxW, maxH := sw-2*SafePad, sh-2*SafePad
	for pi := range c.Pages {
		p := &c.Pages[pi]
		if p.ID == "" {
			p.ID = fmt.Sprintf("p%d", pi)
		}
		if len(p.ID) > 15 {
			p.ID = truncateUTF8(p.ID, 15)
		}
		p.Title = truncateUTF8(p.Title, MaxTitleBytes)
		if p.Widgets == nil {
			p.Widgets = []Widget{}
		}
		for wi := range p.Widgets {
			w := &p.Widgets[wi]
			if w.ID == "" {
				w.ID = fmt.Sprintf("w%d", wi)
			}
			if len(w.ID) > 15 {
				w.ID = truncateUTF8(w.ID, 15)
			}
			if w.W < 8 {
				w.W = 8
			} else if w.W > maxW {
				w.W = maxW
			}
			if w.H < 8 {
				w.H = 8
			} else if w.H > maxH {
				w.H = maxH
			}
			if w.X < SafePad {
				w.X = SafePad
			} else if w.X > sw-SafePad-w.W {
				w.X = sw - SafePad - w.W
			}
			if w.Y < SafePad {
				w.Y = SafePad
			} else if w.Y > sh-SafePad-w.H {
				w.Y = sh - SafePad - w.H
			}
			if w.Style == nil {
				w.Style = &Style{}
			}
			st := w.Style
			if st.Size == "" {
				st.Size = "md"
			}
			if st.Align == "" {
				st.Align = "left"
			}
			if st.Bg == "" {
				st.Bg = defaultBg(w.Type)
			}
			if st.Variant == "" {
				st.Variant = defaultVariant(w.Type)
			}
			if w.Opacity == nil {
				o := 100
				w.Opacity = &o
			}
			switch w.Type {
			case "gauge", "bar", "spark":
				if w.Min == nil {
					mn := 0.0
					w.Min = &mn
				}
				if w.Max == nil {
					mx := 100.0
					w.Max = &mx
				}
			}
			if (w.Type == "text" || w.Type == "sticker") && w.Style.Bg == "" {
				w.Style.Bg = "none"
			}
		}
	}
	if c.Pages == nil {
		c.Pages = []Page{}
	}
	return nil
}

func truncateUTF8(s string, maxBytes int) string {
	if len(s) <= maxBytes {
		return s
	}
	b := []byte(s)[:maxBytes]
	// Drop any trailing incomplete UTF-8 sequence (lead byte without its
	// continuation bytes) so the result is still valid UTF-8.
	for len(b) > 0 && !utf8.Valid(b) {
		b = b[:len(b)-1]
	}
	return string(b)
}

// Validate checks the config against the same limits enforced by the firmware.
func (c *Config) Validate() error {
	if c.V != 1 {
		return fmt.Errorf("配置版本 v 必须为 1")
	}
	if c.Theme != "" {
		found := false
		for _, t := range Themes() {
			if t.ID == c.Theme {
				found = true
				break
			}
		}
		if !found {
			return fmt.Errorf("未知主题 %q", c.Theme)
		}
	}
	if len(c.Name) > MaxNameBytes {
		return fmt.Errorf("名称过长（最多 %d 字节）", MaxNameBytes)
	}
	if c.Tokens != nil {
		o := c.Tokens
		for name, v := range map[string]string{"bg": o.Bg, "card": o.Card, "text": o.Text, "muted": o.Muted, "accent": o.Accent} {
			if v != "" && !ValidColor(v) {
				return fmt.Errorf("tokens.%s 颜色格式应为 #RRGGBB", name)
			}
		}
		if o.Radius != nil && (*o.Radius < 0 || *o.Radius > 30) {
			return fmt.Errorf("tokens.radius 需在 0~30 之间")
		}
		if o.Border != nil && *o.Border != 0 && *o.Border != 1 {
			return fmt.Errorf("tokens.border 需为 0 或 1")
		}
		if o.CardAlpha != nil && (*o.CardAlpha < 0 || *o.CardAlpha > 100) {
			return fmt.Errorf("tokens.cardAlpha 需在 0~100 之间")
		}
	}
	s := c.Settings
	if s.RotateSec < 0 || s.RotateSec > 600 {
		return fmt.Errorf("settings.rotateSec 需在 0~600 之间")
	}
	if s.ManualPauseSec < 0 || s.ManualPauseSec > 600 {
		return fmt.Errorf("settings.manualPauseSec 需在 0~600 之间")
	}
	if s.DimSec < 0 || s.DimSec > 3600 {
		return fmt.Errorf("settings.dimSec 需在 0~3600 之间")
	}
	if s.OffSec < 0 || s.OffSec > 3600 {
		return fmt.Errorf("settings.offSec 需在 0~3600 之间")
	}
	if s.Orient != 0 && s.Orient != 90 && s.Orient != 180 && s.Orient != 270 {
		return fmt.Errorf("settings.orient 只能为 0/90/180/270（当前 %d）", s.Orient)
	}
	sw, sh := c.screenSize()
	if len(c.Pages) < 1 || len(c.Pages) > MaxPages {
		return fmt.Errorf("页面数量需在 1~%d 之间（当前 %d）", MaxPages, len(c.Pages))
	}
	total := 0
	pageIDs := map[string]bool{}
	for pi := range c.Pages {
		p := &c.Pages[pi]
		path := fmt.Sprintf("pages[%d]", pi)
		if len(p.ID) > 15 || (p.ID != "" && !idRe.MatchString(p.ID)) {
			return fmt.Errorf("%s.id 只能包含字母、数字、_、-，且不超过 15 个字符", path)
		}
		if p.ID != "" {
			if pageIDs[p.ID] {
				return fmt.Errorf("%s.id 重复: %s", path, p.ID)
			}
			pageIDs[p.ID] = true
		}
		if len(p.Title) > MaxTitleBytes {
			return fmt.Errorf("%s.title 过长（最多 %d 字节）", path, MaxTitleBytes)
		}
		if len(p.Widgets) > MaxWidgetsPage {
			return fmt.Errorf("%s 组件过多（每页最多 %d 个，当前 %d 个）", path, MaxWidgetsPage, len(p.Widgets))
		}
		total += len(p.Widgets)
		for wi := range p.Widgets {
			w := &p.Widgets[wi]
			wpath := fmt.Sprintf("%s.widgets[%d]", path, wi)
			if err := validateWidget(w, sw, sh); err != nil {
				return fmt.Errorf("%s: %w", wpath, err)
			}
		}
	}
	if total > MaxWidgetsTotal {
		return fmt.Errorf("组件总数过多（最多 %d 个，当前 %d 个）", MaxWidgetsTotal, total)
	}
	body, err := json.Marshal(c)
	if err != nil {
		return fmt.Errorf("配置序列化失败: %w", err)
	}
	if len(body) > MaxConfigBytes {
		return fmt.Errorf("配置体积过大（%d 字节，上限 %d 字节），请精简文字或减少组件", len(body), MaxConfigBytes)
	}
	return nil
}

func validateWidget(w *Widget, sw, sh int) error {
	if !ValidWidgetType(w.Type) {
		return fmt.Errorf("不支持的组件类型 %q", w.Type)
	}
	if w.ID == "" || !idRe.MatchString(w.ID) {
		return fmt.Errorf("组件 id 只能包含字母、数字、_、-，且不超过 15 个字符")
	}
	maxW, maxH := sw-2*SafePad, sh-2*SafePad
	if w.W < 8 || w.W > maxW {
		return fmt.Errorf("宽度需在 8~%d 之间（当前 %d，屏幕左右各预留 %dpx 边距）", maxW, w.W, SafePad)
	}
	if w.H < 8 || w.H > maxH {
		return fmt.Errorf("高度需在 8~%d 之间（当前 %d，屏幕上下各预留 %dpx 边距）", maxH, w.H, SafePad)
	}
	if w.X < SafePad || w.X+w.W > sw-SafePad {
		return fmt.Errorf("组件需完整位于屏幕左右 %dpx 安全边距内（x 需在 %d~%d 之间，当前 %d，宽 %d）",
			SafePad, SafePad, sw-SafePad-w.W, w.X, w.W)
	}
	if w.Y < SafePad || w.Y+w.H > sh-SafePad {
		return fmt.Errorf("组件需完整位于屏幕上下 %dpx 安全边距内（y 需在 %d~%d 之间，当前 %d，高 %d）",
			SafePad, SafePad, sh-SafePad-w.H, w.Y, w.H)
	}
	if w.Rot < -180 || w.Rot > 180 {
		return fmt.Errorf("旋转角度需在 -180~180 之间（当前 %d）", w.Rot)
	}
	if w.Z < -20 || w.Z > 100 {
		return fmt.Errorf("图层 z 需在 -20~100 之间（当前 %d）", w.Z)
	}
	if w.Opacity != nil && (*w.Opacity < 0 || *w.Opacity > 100) {
		return fmt.Errorf("不透明度需在 0~100 之间")
	}
	if len(w.Metric) > MaxMetricBytes {
		return fmt.Errorf("指标 key 过长（最多 %d 字节）", MaxMetricBytes)
	}
	if len(w.Label) > MaxLabelBytes {
		return fmt.Errorf("标签过长（最多 %d 字节，约 8 个汉字）", MaxLabelBytes)
	}
	if len(w.Unit) > MaxUnitBytes {
		return fmt.Errorf("单位过长（最多 %d 字节）", MaxUnitBytes)
	}
	if len(w.Text) > MaxTextBytes {
		return fmt.Errorf("文本过长（最多 %d 字节，约 32 个汉字）", MaxTextBytes)
	}
	if w.Style != nil {
		st := w.Style
		if st.Accent != "" && !ValidColor(st.Accent) {
			return fmt.Errorf("强调色格式应为 #RRGGBB")
		}
		if st.Color != "" && !ValidColor(st.Color) {
			return fmt.Errorf("文字颜色格式应为 #RRGGBB")
		}
		switch st.Size {
		case "", "sm", "md", "lg":
		default:
			return fmt.Errorf("字号只能为 sm/md/lg")
		}
		switch st.Align {
		case "", "left", "center", "right":
		default:
			return fmt.Errorf("对齐方式只能为 left/center/right")
		}
		switch st.Bg {
		case "", "card", "none":
		default:
			return fmt.Errorf("背景只能为 card/none")
		}
		if st.BgAlpha != nil && (*st.BgAlpha < 0 || *st.BgAlpha > 100) {
			return fmt.Errorf("背景不透明度需在 0~100 之间")
		}
	}

	switch w.Type {
	case "gauge", "bar", "stat", "spark":
		if w.Metric == "" {
			return fmt.Errorf("请选择绑定指标")
		}
		if w.Type != "stat" {
			if w.Min == nil || w.Max == nil {
				return fmt.Errorf("缺少 min/max")
			}
			if !(*w.Max > *w.Min) {
				return fmt.Errorf("最大值必须大于最小值")
			}
			if *w.Min < -1e6 || *w.Min > 1e6 || *w.Max < -1e6 || *w.Max > 1e6 {
				return fmt.Errorf("min/max 超出范围")
			}
		}
		if w.Style != nil {
			switch w.Type {
			case "gauge":
				switch w.Style.Variant {
				case "", "ring", "arc", "solid":
				default:
					return fmt.Errorf("环形仪表样式只能为 ring/arc/solid")
				}
			case "bar":
				switch w.Style.Variant {
				case "", "smooth", "seg":
				default:
					return fmt.Errorf("进度条样式只能为 smooth/seg")
				}
			case "spark":
				switch w.Style.Variant {
				case "", "line", "area":
				default:
					return fmt.Errorf("趋势图样式只能为 line/area")
				}
			}
		}
	case "text":
		if w.Text == "" && w.Metric == "" {
			return fmt.Errorf("文本组件需要填写文字或绑定指标")
		}
	case "clock":
	case "sticker":
		if w.Asset == "" {
			return fmt.Errorf("贴图组件缺少素材")
		}
		if !ValidAssetID(w.Asset) {
			return fmt.Errorf("贴图素材 id 只能包含字母、数字、_、-，且不超过 11 个字符")
		}
	}
	return nil
}

// CanonicalJSON returns the compact JSON representation sent to the device.
func (c *Config) CanonicalJSON() ([]byte, error) {
	if err := c.Normalize(); err != nil {
		return nil, err
	}
	return json.Marshal(c)
}

// Hash returns the short content hash used for applied-config status.
func (c *Config) Hash() (string, error) {
	body, err := c.CanonicalJSON()
	if err != nil {
		return "", err
	}
	sum := sha256.Sum256(body)
	return hex.EncodeToString(sum[:8]), nil
}

// AssetUpload describes a sticker bitmap uploaded from the browser.
type AssetUpload struct {
	ID   string `json:"id"`
	W    int    `json:"w"`
	H    int    `json:"h"`
	Fmt  int    `json:"fmt"` // 0 RGB565, 1 RGB565A8
	Data []byte `json:"-"`
	B64  string `json:"data"`
}

func (a *AssetUpload) Validate() error {
	if !ValidAssetID(a.ID) {
		return fmt.Errorf("贴图 id 只能包含字母、数字、_、-，且不超过 11 个字符")
	}
	if a.W < 1 || a.H < 1 || a.W > MaxAssetDim || a.H > MaxAssetDim {
		return fmt.Errorf("贴图尺寸需在 1~%d 像素之间（当前 %dx%d）", MaxAssetDim, a.W, a.H)
	}
	if a.Fmt != 0 && a.Fmt != 1 {
		return fmt.Errorf("贴图格式只能为 RGB565 或 RGB565A8")
	}
	bpp := 2
	if a.Fmt == 1 {
		bpp = 3
	}
	if len(a.Data) != a.W*a.H*bpp || len(a.Data) == 0 || len(a.Data) > MaxAssetBytes {
		return fmt.Errorf("贴图像素数据大小不匹配（%d 字节，期望 %d）", len(a.Data), a.W*a.H*bpp)
	}
	return nil
}

// Hash returns the CRC32 hex string used by the device asset protocol.
func (a *AssetUpload) Hash() string {
	return fmt.Sprintf("%08x", crc32IEEE(a.Data))
}

// MetricCatalog describes one live metric available for binding.
type MetricDescriptor struct {
	Key   string `json:"key"`
	Label string `json:"label"`
	Group string `json:"group"`
	Unit  string `json:"unit"`
	Kind  string `json:"kind"` // "num" or "str"
}

// ValidateDataValue checks a single metric value before pushing to the device.
func ValidateDataValue(key string, v any) bool {
	if len(key) == 0 || len(key) > MaxMetricBytes {
		return false
	}
	switch val := v.(type) {
	case float64:
		return true
	case int:
		return true
	case string:
		return len(val) <= MaxValueStrBytes
	case bool:
		return true
	}
	return false
}

// TextBytes returns the UTF-8 byte length, used by UI constraint messages.
func TextBytes(s string) int { return len([]byte(s)) }

// TrimToBytes truncates s to at most max bytes on a UTF-8 boundary.
func TrimToBytes(s string, max int) string {
	if len(s) <= max {
		return strings.TrimSpace(s)
	}
	return truncateUTF8(s, max)
}

func crc32IEEE(b []byte) uint32 { return crc32.ChecksumIEEE(b) }
