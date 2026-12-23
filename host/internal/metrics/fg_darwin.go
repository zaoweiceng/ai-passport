//go:build darwin

package metrics

import (
	"context"
	"os/exec"
	"strings"
	"time"
)

// foregroundApp asks System Events for the frontmost application name.
func foregroundApp() string {
	ctx, cancel := context.WithTimeout(context.Background(), 1500*time.Millisecond)
	defer cancel()
	out, err := exec.CommandContext(ctx, "osascript",
		"-e", `tell application "System Events" to get name of first application process whose frontmost is true`).Output()
	if err != nil {
		return ""
	}
	return strings.TrimSpace(string(out))
}
