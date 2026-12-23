// Package web embeds the browser configurator assets.
package web

import "embed"

// Files holds the static configurator (index.html, app.js, app.css).
//
//go:embed static
var Files embed.FS
