package server

import (
	"context"
	"encoding/base64"
	"encoding/json"
	"errors"
	"fmt"
	"hash/crc32"
	"io"
	"net/http"
	"os"
	"path/filepath"
	"regexp"
	"sort"
	"strings"
	"time"

	"passport-dash/internal/device"
	"passport-dash/internal/imaging"
	"passport-dash/internal/metrics"
	"passport-dash/internal/model"
	"passport-dash/internal/scenes"
	"passport-dash/internal/store"
)

var portNameRe = regexp.MustCompile(`^[A-Za-z0-9_./:\\-]{1,80}$`)

// readConfigBody accepts either {"config": {...}} or a bare config object.
func readConfigBody(r *http.Request) (*model.Config, bool, error) {
	raw, err := io.ReadAll(http.MaxBytesReader(nil, r.Body, 512<<10))
	r.Body.Close()
	if err != nil {
		return nil, false, fmt.Errorf("读取请求体失败: %w", err)
	}
	if len(strings.TrimSpace(string(raw))) == 0 {
		return nil, false, nil
	}
	var env struct {
		Config json.RawMessage `json:"config"`
	}
	if err := json.Unmarshal(raw, &env); err == nil && len(env.Config) > 0 && string(env.Config) != "null" {
		var cfg model.Config
		if err := json.Unmarshal(env.Config, &cfg); err != nil {
			return nil, true, fmt.Errorf("配置解析失败: %w", err)
		}
		return &cfg, true, nil
	}
	// Empty JSON objects (e.g. POST /api/apply with {}) mean "use the stored draft".
	var probe map[string]json.RawMessage
	if err := json.Unmarshal(raw, &probe); err == nil {
		if _, hasPages := probe["pages"]; !hasPages {
			if _, hasV := probe["v"]; !hasV {
				return nil, false, nil
			}
		}
	}
	var cfg model.Config
	if err := json.Unmarshal(raw, &cfg); err != nil {
		return nil, true, fmt.Errorf("配置解析失败: %w", err)
	}
	return &cfg, true, nil
}

func (s *Server) handleState(w http.ResponseWriter, r *http.Request) {
	if r.Method != http.MethodGet {
		writeErr(w, http.StatusMethodNotAllowed, "仅支持 GET")
		return
	}
	type stateOut struct {
		OK            bool                     `json:"ok"`
		Version       string                   `json:"version"`
		Now           int64                    `json:"now"`
		Themes        []model.Theme            `json:"themes"`
		Palette       []string                 `json:"palette"`
		Catalog       []model.MetricDescriptor `json:"catalog"`
		DefaultConfig *model.Config            `json:"defaultConfig"`
		Draft         *model.Config            `json:"draft"`
		DraftMeta     DraftMeta                `json:"draftMeta"`
		Applied       *model.Config            `json:"applied"`
		AppliedHash   string                   `json:"appliedHash"`
		AppliedAt     time.Time                `json:"appliedAt"`
		Device        device.State             `json:"device"`
		DeviceStatus  map[string]any           `json:"deviceStatus"`
		DeviceAssets  []device.AssetInfo       `json:"deviceAssets"`
		Scenes        []scenes.Rule            `json:"scenes"`
		Assets        []store.AssetRecord      `json:"assets"`
		DeviceRecord  store.DeviceRecord       `json:"deviceRecord"`
		Settings      store.Settings           `json:"settings"`
		DataHz        float64                  `json:"dataHz"`
		Busy          string                   `json:"busy"`
		ActiveRule    string                   `json:"activeRule"`
		Ports         []device.PortInfo        `json:"ports"`
		StoreDir      string                   `json:"storeDir"`
		Metrics       map[string]any           `json:"metrics"`
	}
	out := stateOut{
		OK:           true,
		Version:      s.opts.Version,
		Now:          time.Now().UnixMilli(),
		Themes:       model.Themes(),
		Palette:      model.Palette(),
		Catalog:      metrics.Catalog(),
		Device:       s.mgr.State(),
		DeviceStatus: s.mgr.DeviceStatus(),
		StoreDir:     s.st.Dir(),
		Metrics:      s.col.Snapshot(),
	}
	s.st.Read(func(st *store.State) {
		out.Draft = st.Draft
		out.Applied = st.Applied
		out.AppliedHash = st.AppliedHash
		out.AppliedAt = st.AppliedAt
		out.Scenes = append([]scenes.Rule(nil), st.Scenes...)
		out.Assets = append([]store.AssetRecord(nil), st.Assets...)
		if out.Assets == nil {
			out.Assets = []store.AssetRecord{}
		}
		out.DeviceRecord = st.Device
		out.Settings = st.Settings
	})
	if out.Draft == nil {
		def := model.DefaultConfig()
		out.Draft = def
		out.DefaultConfig = model.DefaultConfig()
	} else {
		out.DefaultConfig = model.DefaultConfig()
	}
	if out.Scenes == nil {
		out.Scenes = []scenes.Rule{}
	}
	out.DraftMeta = draftMeta(out.Draft)
	if out.DeviceAssets == nil {
		out.DeviceAssets = []device.AssetInfo{}
	}
	s.mu.Lock()
	out.Busy = s.busy
	out.ActiveRule = s.activeRule
	out.Ports = append([]device.PortInfo(nil), s.ports...)
	devAssets := append([]device.AssetInfo(nil), s.deviceAssets...)
	s.mu.Unlock()
	if out.Ports == nil {
		out.Ports = []device.PortInfo{}
	}
	_ = devAssets
	s.st.Read(func(st *store.State) { out.Settings = st.Settings })
	out.DataHz = s.dataHz()
	writeJSON(w, http.StatusOK, out)
}

func (s *Server) handleDraft(w http.ResponseWriter, r *http.Request) {
	switch r.Method {
	case http.MethodGet:
		var draft *model.Config
		s.st.Read(func(st *store.State) { draft = st.Draft })
		if draft == nil {
			draft = model.DefaultConfig()
		}
		writeOK(w, map[string]any{"draft": draft, "meta": draftMeta(draft)})
	case http.MethodPut, http.MethodPost:
		cfg, provided, err := readConfigBody(r)
		if err != nil {
			writeErr(w, http.StatusBadRequest, err.Error())
			return
		}
		if !provided || cfg == nil {
			writeErr(w, http.StatusBadRequest, "缺少配置内容")
			return
		}
		if err := cfg.Normalize(); err != nil {
			writeErr(w, http.StatusBadRequest, err.Error())
			return
		}
		if err := s.st.Update(func(st *store.State) { st.Draft = cfg }); err != nil {
			writeErr(w, http.StatusInternalServerError, "保存草稿失败: "+err.Error())
			return
		}
		writeOK(w, map[string]any{"draft": cfg, "meta": draftMeta(cfg)})
	default:
		writeErr(w, http.StatusMethodNotAllowed, "仅支持 GET/PUT/POST")
	}
}

// stickerIDs returns the asset ids referenced by sticker widgets in cfg.
func stickerIDs(cfg *model.Config) []string {
	seen := map[string]bool{}
	var ids []string
	for _, p := range cfg.Pages {
		for _, wd := range p.Widgets {
			if wd.Type == "sticker" && wd.Asset != "" && !seen[wd.Asset] {
				seen[wd.Asset] = true
				ids = append(ids, wd.Asset)
			}
		}
	}
	sort.Strings(ids)
	return ids
}

// loadAssetUpload re-encodes a host-stored sticker PNG for the device.
func (s *Server) loadAssetUpload(id string) (*model.AssetUpload, error) {
	var rec *store.AssetRecord
	var dir string
	s.st.Read(func(st *store.State) {
		dir = s.st.AssetDir()
		for i := range st.Assets {
			if st.Assets[i].ID == id {
				c := st.Assets[i]
				rec = &c
				break
			}
		}
	})
	if rec == nil {
		return nil, fmt.Errorf("贴图 %s 在主机素材库中不存在，请重新上传", id)
	}
	data, err := os.ReadFile(filepath.Join(dir, rec.File))
	if err != nil {
		return nil, fmt.Errorf("贴图 %s 的素材文件读取失败: %w", id, err)
	}
	img, _, err := imaging.Decode(data)
	if err != nil {
		return nil, fmt.Errorf("贴图 %s 解析失败: %w", id, err)
	}
	res, err := imaging.Convert(img, model.MaxAssetDim)
	if err != nil {
		return nil, fmt.Errorf("贴图 %s 编码失败: %w", id, err)
	}
	up := &model.AssetUpload{ID: id, W: res.W, H: res.H, Fmt: res.Fmt, Data: res.Data}
	if err := up.Validate(); err != nil {
		return nil, err
	}
	return up, nil
}

func deviceAssetSet(items []device.AssetInfo) map[string]device.AssetInfo {
	m := make(map[string]device.AssetInfo, len(items))
	for _, it := range items {
		m[it.ID] = it
	}
	return m
}

func httpStatusForErr(err error) int {
	if err == nil {
		return http.StatusOK
	}
	var nack *device.NackError
	if errors.As(err, &nack) {
		return http.StatusBadRequest
	}
	if errors.Is(err, device.ErrNotConnected) {
		return http.StatusConflict
	}
	if errors.Is(err, device.ErrTimeout) || errors.Is(err, context.DeadlineExceeded) {
		return http.StatusGatewayTimeout
	}
	if errors.Is(err, device.ErrTooLarge) {
		return http.StatusBadRequest
	}
	return http.StatusBadGateway
}

func (s *Server) handleApply(w http.ResponseWriter, r *http.Request) {
	if r.Method != http.MethodPost {
		writeErr(w, http.StatusMethodNotAllowed, "仅支持 POST")
		return
	}
	cfg, provided, err := readConfigBody(r)
	if err != nil {
		writeErr(w, http.StatusBadRequest, err.Error())
		return
	}
	if !provided || cfg == nil {
		s.st.Read(func(st *store.State) {
			if st.Draft != nil {
				c := *st.Draft
				cfg = &c
			}
		})
	}
	if cfg == nil {
		cfg = model.DefaultConfig()
	}
	if err := cfg.Normalize(); err != nil {
		writeErr(w, http.StatusBadRequest, err.Error())
		return
	}
	if err := cfg.Validate(); err != nil {
		writeJSON(w, http.StatusBadRequest, map[string]any{"ok": false, "error": err.Error(), "meta": draftMeta(cfg)})
		return
	}
	if !s.mgr.Connected() {
		writeErr(w, http.StatusConflict, device.ErrNotConnected.Error())
		return
	}
	ctx, cancel := context.WithTimeout(r.Context(), 30*time.Second)
	defer cancel()

	// Make sure every sticker referenced by the config exists on the device.
	want := stickerIDs(cfg)
	if len(want) > 0 {
		items, lerr := s.mgr.ListAssets(ctx)
		if lerr != nil {
			writeErr(w, httpStatusForErr(lerr), "读取设备贴图列表失败: "+lerr.Error())
			return
		}
		have := deviceAssetSet(items)
		var uploaded []string
		for _, id := range want {
			dev, ok := have[id]
			if !ok || dev.W == 0 {
				up, lerr := s.loadAssetUpload(id)
				if lerr != nil {
					writeErr(w, http.StatusBadRequest, lerr.Error())
					return
				}
				if dev, ok := have[id]; ok && dev.ID != "" {
					// Same id but different size/format: re-upload to overwrite the slot.
					_ = dev
				}
				s.setBusy("上传贴图 " + id)
				uerr := s.mgr.UploadAsset(ctx, up, nil)
				s.setBusy("")
				if uerr != nil {
					writeErr(w, httpStatusForErr(uerr), fmt.Sprintf("上传贴图 %s 失败: %v", id, uerr))
					return
				}
				uploaded = append(uploaded, id)
			}
		}
		s.refreshAssets(ctx)
		if len(uploaded) > 0 {
			s.logf("应用前已上传贴图: %s", strings.Join(uploaded, ", "))
		}
	}

	s.setBusy("应用配置")
	res, aerr := s.mgr.ApplyConfig(ctx, cfg)
	s.setBusy("")
	if aerr != nil {
		writeErr(w, httpStatusForErr(aerr), "应用失败: "+aerr.Error())
		return
	}
	now := time.Now()
	if err := s.st.Update(func(st *store.State) {
		st.Applied = cfg
		st.Draft = cfg
		st.AppliedHash = res.Hash
		st.AppliedAt = now
	}); err != nil {
		writeErr(w, http.StatusInternalServerError, "配置已应用但保存到主机失败: "+err.Error())
		return
	}
	writeOK(w, map[string]any{
		"hash": res.Hash, "page": res.Page, "pages": res.Pages, "cfg": res.Cfg,
	})
}

func (s *Server) handleRead(w http.ResponseWriter, r *http.Request) {
	if r.Method != http.MethodPost {
		writeErr(w, http.StatusMethodNotAllowed, "仅支持 POST")
		return
	}
	if !s.mgr.Connected() {
		writeErr(w, http.StatusConflict, device.ErrNotConnected.Error())
		return
	}
	ctx, cancel := context.WithTimeout(r.Context(), 8*time.Second)
	defer cancel()
	cfg, hash, err := s.mgr.GetConfig(ctx)
	if err != nil {
		writeErr(w, httpStatusForErr(err), "从设备读取配置失败: "+err.Error())
		return
	}
	_ = hash
	meta := draftMeta(cfg)
	now := time.Now()
	if err := s.st.Update(func(st *store.State) {
		st.Applied = cfg
		st.Draft = cfg
		st.AppliedHash = meta.Hash
		st.AppliedAt = now
	}); err != nil {
		writeErr(w, http.StatusInternalServerError, "保存失败: "+err.Error())
		return
	}
	writeOK(w, map[string]any{"config": cfg, "meta": meta, "hash": meta.Hash})
}

func (s *Server) handlePage(w http.ResponseWriter, r *http.Request) {
	if r.Method != http.MethodPost {
		writeErr(w, http.StatusMethodNotAllowed, "仅支持 POST")
		return
	}
	var body struct {
		N int `json:"n"`
	}
	if err := decodeBody(r, &body); err != nil {
		writeErr(w, http.StatusBadRequest, "请求格式错误: "+err.Error())
		return
	}
	if !s.mgr.Connected() {
		writeErr(w, http.StatusConflict, device.ErrNotConnected.Error())
		return
	}
	ctx, cancel := context.WithTimeout(r.Context(), 5*time.Second)
	defer cancel()
	if err := s.mgr.SetPage(ctx, body.N); err != nil {
		writeErr(w, httpStatusForErr(err), "切换页面失败: "+err.Error())
		return
	}
	writeOK(w, map[string]any{"page": body.N})
}

func (s *Server) handleScenes(w http.ResponseWriter, r *http.Request) {
	switch r.Method {
	case http.MethodGet:
		var rules []scenes.Rule
		s.st.Read(func(st *store.State) { rules = append([]scenes.Rule(nil), st.Scenes...) })
		if rules == nil {
			rules = []scenes.Rule{}
		}
		writeOK(w, map[string]any{"rules": rules})
	case http.MethodPut, http.MethodPost:
		var body struct {
			Rules []scenes.Rule `json:"rules"`
		}
		if err := decodeBody(r, &body); err != nil {
			writeErr(w, http.StatusBadRequest, "请求格式错误: "+err.Error())
			return
		}
		seen := map[string]bool{}
		for i := range body.Rules {
			rule := &body.Rules[i]
			if strings.TrimSpace(rule.ID) == "" {
				rule.ID = fmt.Sprintf("r%d-%d", time.Now().UnixNano()%1e6, i+1)
			}
			if seen[rule.ID] {
				rule.ID = fmt.Sprintf("%s-%d", rule.ID, i+1)
			}
			seen[rule.ID] = true
			if rule.Match == "" {
				rule.Match = "all"
			}
			if rule.HoldSec == 0 {
				rule.HoldSec = 10
			}
			if rule.Page < 0 {
				rule.Page = 0
			}
			if err := scenes.Validate(*rule); err != nil {
				writeErr(w, http.StatusBadRequest, fmt.Sprintf("规则「%s」无效: %v", rule.Name, err))
				return
			}
		}
		if err := s.st.Update(func(st *store.State) { st.Scenes = body.Rules }); err != nil {
			writeErr(w, http.StatusInternalServerError, "保存规则失败: "+err.Error())
			return
		}
		s.mu.Lock()
		s.activeRule = ""
		s.pendingRule = ""
		s.mu.Unlock()
		if body.Rules == nil {
			body.Rules = []scenes.Rule{}
		}
		writeOK(w, map[string]any{"rules": body.Rules})
	default:
		writeErr(w, http.StatusMethodNotAllowed, "仅支持 GET/PUT")
	}
}

func (s *Server) pushAssetToDevice(up *model.AssetUpload) error {
	if !s.mgr.Connected() {
		return device.ErrNotConnected
	}
	ctx, cancel := context.WithTimeout(context.Background(), 20*time.Second)
	defer cancel()
	s.setBusy("上传贴图 " + up.ID)
	defer s.setBusy("")
	if err := s.mgr.UploadAsset(ctx, up, nil); err != nil {
		return err
	}
	s.refreshAssets(ctx)
	return nil
}

func (s *Server) handleAssets(w http.ResponseWriter, r *http.Request) {
	switch r.Method {
	case http.MethodGet:
		var assets []store.AssetRecord
		s.st.Read(func(st *store.State) { assets = append([]store.AssetRecord(nil), st.Assets...) })
		if assets == nil {
			assets = []store.AssetRecord{}
		}
		s.mu.Lock()
		dev := append([]device.AssetInfo(nil), s.deviceAssets...)
		s.mu.Unlock()
		if dev == nil {
			dev = []device.AssetInfo{}
		}
		writeOK(w, map[string]any{"assets": assets, "deviceAssets": dev})
	case http.MethodPost, http.MethodPut:
		var body struct {
			ID     string `json:"id"`
			Name   string `json:"name"`
			Data   string `json:"data"`
			MaxDim int    `json:"maxDim"`
			Push   *bool  `json:"push"`
		}
		if err := decodeBody(r, &body); err != nil {
			writeErr(w, http.StatusBadRequest, "请求格式错误: "+err.Error())
			return
		}
		if body.Data == "" {
			writeErr(w, http.StatusBadRequest, "缺少图片数据")
			return
		}
		rawB64 := body.Data
		if i := strings.Index(rawB64, ","); strings.HasPrefix(rawB64, "data:") && i > 0 {
			rawB64 = rawB64[i+1:]
		}
		raw, err := base64.StdEncoding.DecodeString(strings.TrimSpace(rawB64))
		if err != nil {
			if raw2, e2 := base64.RawStdEncoding.DecodeString(strings.TrimSpace(rawB64)); e2 == nil {
				raw = raw2
			} else {
				writeErr(w, http.StatusBadRequest, "图片数据不是有效的 Base64")
				return
			}
		}
		img, _, err := imaging.Decode(raw)
		if err != nil {
			writeErr(w, http.StatusBadRequest, err.Error())
			return
		}
		maxDim := body.MaxDim
		if maxDim <= 0 || maxDim > model.MaxAssetDim {
			maxDim = model.MaxAssetDim
		}
		res, err := imaging.Convert(img, maxDim)
		if err != nil {
			writeErr(w, http.StatusBadRequest, err.Error())
			return
		}
		id := strings.TrimSpace(body.ID)
		if id == "" {
			id = fmt.Sprintf("s%08x", crc32.ChecksumIEEE(res.Data))
			if len(id) > 11 {
				id = id[:11]
			}
		}
		up := &model.AssetUpload{ID: id, W: res.W, H: res.H, Fmt: res.Fmt, Data: res.Data}
		if err := up.Validate(); err != nil {
			writeErr(w, http.StatusBadRequest, err.Error())
			return
		}
		// Render a PNG preview at the converted pixel dimensions.
		pngData, err := imaging.RenderPNG(img, res.W, res.H)
		if err != nil {
			writeErr(w, http.StatusInternalServerError, "生成预览图失败: "+err.Error())
			return
		}
		file := up.ID + ".png"
		dir := s.st.AssetDir()
		if err := os.WriteFile(filepath.Join(dir, file), pngData, 0o644); err != nil {
			writeErr(w, http.StatusInternalServerError, "保存贴图文件失败: "+err.Error())
			return
		}
		rec := store.AssetRecord{
			ID: up.ID, W: res.W, H: res.H, Fmt: res.Fmt, Size: len(res.Data),
			Crc: up.Hash(), File: file, UpdatedAt: time.Now(),
		}
		if err := s.st.Update(func(st *store.State) {
			replaced := false
			for i := range st.Assets {
				if st.Assets[i].ID == rec.ID {
					st.Assets[i] = rec
					replaced = true
					break
				}
			}
			if !replaced {
				st.Assets = append(st.Assets, rec)
			}
		}); err != nil {
			writeErr(w, http.StatusInternalServerError, "保存贴图记录失败: "+err.Error())
			return
		}
		// Push to device when connected (and requested, default yes).
		shouldPush := body.Push == nil || *body.Push
		uploaded := false
		uploadErr := ""
		if shouldPush && s.mgr.Connected() {
			if err := s.pushAssetToDevice(up); err != nil {
				uploadErr = err.Error()
			} else {
				uploaded = true
			}
		}
		out := map[string]any{
			"asset": rec, "uploaded": uploaded, "preview": "/api/assets/" + rec.ID + "?t=" + fmt.Sprint(time.Now().UnixMilli()),
		}
		if uploadErr != "" {
			out["uploadError"] = uploadErr
		}
		writeOK(w, out)
	default:
		writeErr(w, http.StatusMethodNotAllowed, "仅支持 GET/POST")
	}
}

func (s *Server) handleAssetItem(w http.ResponseWriter, r *http.Request) {
	rest := strings.TrimPrefix(r.URL.Path, "/api/assets/")
	if rest == "" {
		writeErr(w, http.StatusNotFound, "缺少贴图 id")
		return
	}
	id := rest
	push := false
	if strings.HasSuffix(rest, "/push") {
		push = true
		id = strings.TrimSuffix(rest, "/push")
	}
	if !model.ValidAssetID(id) {
		writeErr(w, http.StatusBadRequest, "贴图 id 无效")
		return
	}
	switch {
	case push && r.Method == http.MethodPost:
		up, err := s.loadAssetUpload(id)
		if err != nil {
			writeErr(w, http.StatusBadRequest, err.Error())
			return
		}
		if err := s.pushAssetToDevice(up); err != nil {
			writeErr(w, httpStatusForErr(err), "上传贴图到设备失败: "+err.Error())
			return
		}
		writeOK(w, map[string]any{"id": id, "uploaded": true})
	case r.Method == http.MethodGet || r.Method == http.MethodHead:
		var file string
		s.st.Read(func(st *store.State) {
			for _, a := range st.Assets {
				if a.ID == id {
					file = a.File
					break
				}
			}
		})
		if file == "" {
			writeErr(w, http.StatusNotFound, "贴图不存在")
			return
		}
		full := filepath.Join(s.st.AssetDir(), filepath.Base(file))
		w.Header().Set("Content-Type", "image/png")
		w.Header().Set("Cache-Control", "no-cache")
		http.ServeFile(w, r, full)
	case r.Method == http.MethodDelete:
		var file string
		err := s.st.Update(func(st *store.State) {
			out := st.Assets[:0]
			for _, a := range st.Assets {
				if a.ID == id {
					file = a.File
					continue
				}
				out = append(out, a)
			}
			st.Assets = out
		})
		if err != nil {
			writeErr(w, http.StatusInternalServerError, "删除贴图失败: "+err.Error())
			return
		}
		if file != "" {
			_ = os.Remove(filepath.Join(s.st.AssetDir(), filepath.Base(file)))
		}
		writeOK(w, map[string]any{"id": id, "deleted": true})
	default:
		writeErr(w, http.StatusMethodNotAllowed, "不支持的方法")
	}
}

func (s *Server) handleSettings(w http.ResponseWriter, r *http.Request) {
	switch r.Method {
	case http.MethodGet:
		var st store.Settings
		s.st.Read(func(state *store.State) { st = state.Settings })
		writeOK(w, map[string]any{"settings": st})
	case http.MethodPut, http.MethodPost:
		var body struct {
			DataHz     *float64 `json:"dataHz"`
			SerialPort *string  `json:"serialPort"`
			BLE        *bool    `json:"ble"`
		}
		if err := decodeBody(r, &body); err != nil {
			writeErr(w, http.StatusBadRequest, "请求格式错误: "+err.Error())
			return
		}
		var prev, next store.Settings
		s.st.Read(func(state *store.State) { next = state.Settings })
		prev = next
		if body.DataHz != nil {
			hz := *body.DataHz
			if hz < 0.2 || hz > 10 {
				writeErr(w, http.StatusBadRequest, "刷新间隔需在 0.1~5 秒之间（0.2~10 Hz）")
				return
			}
			next.DataHz = hz
		}
		if body.SerialPort != nil {
			p := strings.TrimSpace(*body.SerialPort)
			if p != "auto" && p != "off" && !portNameRe.MatchString(p) {
				writeErr(w, http.StatusBadRequest, "串口名称无效")
				return
			}
			next.SerialPort = p
		}
		if body.BLE != nil {
			next.BLE = *body.BLE
		}
		if err := s.st.Update(func(state *store.State) { state.Settings = next }); err != nil {
			writeErr(w, http.StatusInternalServerError, "保存设置失败: "+err.Error())
			return
		}
		if next.SerialPort != prev.SerialPort || next.BLE != prev.BLE {
			s.mgr.Kick()
		}
		writeOK(w, map[string]any{"settings": next})
	default:
		writeErr(w, http.StatusMethodNotAllowed, "仅支持 GET/PUT")
	}
}

func (s *Server) handlePing(w http.ResponseWriter, r *http.Request) {
	if r.Method != http.MethodPost {
		writeErr(w, http.StatusMethodNotAllowed, "仅支持 POST")
		return
	}
	if !s.mgr.Connected() {
		writeErr(w, http.StatusConflict, device.ErrNotConnected.Error())
		return
	}
	ctx, cancel := context.WithTimeout(r.Context(), 5*time.Second)
	defer cancel()
	rtt, err := s.mgr.Ping(ctx)
	if err != nil {
		writeErr(w, httpStatusForErr(err), "Ping 失败: "+err.Error())
		return
	}
	writeOK(w, map[string]any{"rttMs": float64(rtt.Microseconds()) / 1000.0})
}

func (s *Server) handlePorts(w http.ResponseWriter, r *http.Request) {
	if r.Method != http.MethodGet {
		writeErr(w, http.StatusMethodNotAllowed, "仅支持 GET")
		return
	}
	ports := device.ListSerialPorts()
	if ports == nil {
		ports = []device.PortInfo{}
	}
	writeOK(w, map[string]any{"ports": ports})
}
