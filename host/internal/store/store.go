// Package store persists the host state (device memory, draft and applied
// configuration, scene rules, settings and uploaded sticker images).
package store

import (
	"encoding/json"
	"errors"
	"os"
	"path/filepath"
	"sync"
	"time"

	"passport-dash/internal/model"
	"passport-dash/internal/scenes"
)

// DeviceRecord remembers the last connected device so the host reconnects
// automatically without re-pairing.
type DeviceRecord struct {
	ID        string    `json:"id"`
	Name      string    `json:"name"`
	Transport string    `json:"transport"` // usb | ble
	Address   string    `json:"address"`
	FW        string    `json:"fw"`
	LastSeen  time.Time `json:"lastSeen"`
}

// AssetRecord is a sticker stored on the host (PNG preview + metadata).
type AssetRecord struct {
	ID        string    `json:"id"`
	W         int       `json:"w"`
	H         int       `json:"h"`
	Fmt       int       `json:"fmt"`
	Size      int       `json:"size"`
	Crc       string    `json:"crc"`
	File      string    `json:"file"`
	UpdatedAt time.Time `json:"updatedAt"`
}

// Settings holds user-adjustable host options.
type Settings struct {
	DataHz     float64 `json:"dataHz"`
	SerialPort string  `json:"serialPort"` // auto | off | COMx | /dev/...
	BLE        bool    `json:"ble"`
}

// State is everything persisted between runs.
type State struct {
	Version     int           `json:"version"`
	Device      DeviceRecord  `json:"device"`
	Draft       *model.Config `json:"draft,omitempty"`
	Applied     *model.Config `json:"applied,omitempty"`
	AppliedHash string        `json:"appliedHash,omitempty"`
	AppliedAt   time.Time     `json:"appliedAt,omitempty"`
	Scenes      []scenes.Rule `json:"scenes,omitempty"`
	Settings    Settings      `json:"settings"`
	Assets      []AssetRecord `json:"assets,omitempty"`
}

// Store is a mutex-protected JSON state file plus an assets directory.
type Store struct {
	mu      sync.Mutex
	dir     string
	path    string
	assetDi string
	state   State
}

// DefaultDir returns the per-user configuration directory.
func DefaultDir() string {
	if base, err := os.UserConfigDir(); err == nil && base != "" {
		return filepath.Join(base, "passport-dash")
	}
	return ".passport-dash"
}

// Open loads (or creates) the state in dir.
func Open(dir string) (*Store, error) {
	if dir == "" {
		dir = DefaultDir()
	}
	s := &Store{
		dir:     dir,
		path:    filepath.Join(dir, "state.json"),
		assetDi: filepath.Join(dir, "assets"),
	}
	if err := os.MkdirAll(s.assetDi, 0o755); err != nil {
		return nil, err
	}
	s.state = State{Version: 1, Settings: Settings{DataHz: 1, SerialPort: "auto", BLE: true}}
	data, err := os.ReadFile(s.path)
	if err == nil {
		var loaded State
		if jerr := json.Unmarshal(data, &loaded); jerr == nil {
			s.state = loaded
			if s.state.Version == 0 {
				s.state.Version = 1
			}
			if s.state.Settings.DataHz <= 0 {
				s.state.Settings.DataHz = 1
			}
			if s.state.Settings.SerialPort == "" {
				s.state.Settings.SerialPort = "auto"
			}
		}
	} else if !errors.Is(err, os.ErrNotExist) {
		return nil, err
	}
	return s, nil
}

// Dir returns the data directory.
func (s *Store) Dir() string { return s.dir }

// AssetDir returns the sticker image directory.
func (s *Store) AssetDir() string { return s.assetDi }

// Read runs fn with a copy of the state; fn must not retain the state pointer.
func (s *Store) Read(fn func(st *State)) {
	s.mu.Lock()
	defer s.mu.Unlock()
	fn(&s.state)
}

// Update mutates the state under lock and persists it. The callback receives a
// deep copy so a failed save can be reported without exposing partial state.
func (s *Store) Update(fn func(st *State)) error {
	s.mu.Lock()
	defer s.mu.Unlock()
	fn(&s.state)
	return s.saveLocked()
}

func (s *Store) saveLocked() error {
	s.state.Version = 1
	data, err := json.MarshalIndent(&s.state, "", "  ")
	if err != nil {
		return err
	}
	tmp := s.path + ".tmp"
	if err := os.WriteFile(tmp, data, 0o644); err != nil {
		return err
	}
	return os.Rename(tmp, s.path)
}
