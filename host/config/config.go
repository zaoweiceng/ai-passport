// Package configdata embeds the canonical JSON shared by the backend and the firmware generator.
package configdata

import _ "embed"

//go:embed themes.json
var ThemesJSON []byte

//go:embed default_config.json
var DefaultConfigJSON []byte
