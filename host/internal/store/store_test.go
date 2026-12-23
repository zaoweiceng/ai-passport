package store

import (
	"os"
	"path/filepath"
	"testing"

	"passport-dash/internal/model"
	"passport-dash/internal/scenes"
)

func TestOpenFreshDefaults(t *testing.T) {
	dir := t.TempDir()
	st, err := Open(dir)
	if err != nil {
		t.Fatalf("open: %v", err)
	}
	if st.Dir() != dir {
		t.Fatalf("dir = %s", st.Dir())
	}
	if _, err := os.Stat(st.AssetDir()); err != nil {
		t.Fatalf("asset dir missing: %v", err)
	}
	var got State
	st.Read(func(s *State) { got = *s })
	if got.Version != 1 || got.Draft != nil || got.Settings.DataHz != 1 || got.Settings.SerialPort != "auto" || !got.Settings.BLE {
		t.Fatalf("unexpected defaults: %+v", got)
	}
}

func TestUpdatePersistsAcrossReopen(t *testing.T) {
	dir := t.TempDir()
	st, err := Open(dir)
	if err != nil {
		t.Fatalf("open: %v", err)
	}
	cfg := model.DefaultConfig()
	cfg.Name = "持久化测试"
	cfg.Theme = "neon"
	err = st.Update(func(s *State) {
		s.Draft = cfg
		s.Applied = cfg
		s.AppliedHash = "0123456789abcdef"
		s.Settings.DataHz = 4
		s.Assets = append(s.Assets, AssetRecord{ID: "heart", W: 24, H: 24, Fmt: 1, Size: 200, Crc: "abc", File: "heart.png"})
		s.Scenes = append(s.Scenes, scenes.Rule{ID: "r1", Name: "高负载", Enabled: true, Match: "all", Conditions: []scenes.Condition{{Metric: "gpu.pct", Op: "gt", Value: 80}}, Page: 1, HoldSec: 10})
		s.Device = DeviceRecord{ID: "passport-dash", Name: "Passport-Dash", Transport: "usb", FW: "dash-1.0.0"}
	})
	if err != nil {
		t.Fatalf("update: %v", err)
	}
	if _, err := os.Stat(filepath.Join(dir, "state.json")); err != nil {
		t.Fatalf("state.json missing: %v", err)
	}
	st2, err := Open(dir)
	if err != nil {
		t.Fatalf("reopen: %v", err)
	}
	var got State
	st2.Read(func(s *State) { got = *s })
	if got.Draft == nil || got.Draft.Name != "持久化测试" || got.Draft.Theme != "neon" {
		t.Fatalf("draft not persisted: %+v", got.Draft)
	}
	if got.AppliedHash != "0123456789abcdef" || got.Settings.DataHz != 4 {
		t.Fatalf("applied/settings not persisted: %+v", got)
	}
	if len(got.Assets) != 1 || got.Assets[0].ID != "heart" || len(got.Scenes) != 1 || got.Scenes[0].Name != "高负载" {
		t.Fatalf("assets/scenes not persisted: %+v %+v", got.Assets, got.Scenes)
	}
	if got.Device.Transport != "usb" || got.Device.FW != "dash-1.0.0" {
		t.Fatalf("device record not persisted: %+v", got.Device)
	}
}

func TestOpenRepairsMissingSettings(t *testing.T) {
	dir := t.TempDir()
	if err := os.WriteFile(filepath.Join(dir, "state.json"), []byte(`{"version":0,"settings":{"dataHz":0,"serialPort":""}}`), 0o644); err != nil {
		t.Fatal(err)
	}
	st, err := Open(dir)
	if err != nil {
		t.Fatalf("open: %v", err)
	}
	st.Read(func(s *State) {
		if s.Version != 1 || s.Settings.DataHz != 1 || s.Settings.SerialPort != "auto" {
			t.Fatalf("not repaired: %+v", s)
		}
	})
}
