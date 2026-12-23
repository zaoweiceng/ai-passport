//go:build darwin

package metrics

// readGPU is a no-op on macOS: GPU utilisation needs privileged powermetrics.
func readGPU() map[string]any { return nil }
