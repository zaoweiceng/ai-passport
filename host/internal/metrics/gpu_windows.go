//go:build windows

package metrics

import (
	"context"
	"os/exec"
	"strconv"
	"strings"
	"syscall"
	"time"
)

// readGPU queries nvidia-smi. Non-NVIDIA GPUs are not reported (the metric is omitted).
func readGPU() map[string]any {
	ctx, cancel := context.WithTimeout(context.Background(), 1500*time.Millisecond)
	defer cancel()
	cmd := exec.CommandContext(ctx, "nvidia-smi",
		"--query-gpu=utilization.gpu,memory.used,memory.total,temperature.gpu",
		"--format=csv,noheader,nounits")
	cmd.SysProcAttr = &syscall.SysProcAttr{HideWindow: true}
	out, err := cmd.Output()
	if err != nil {
		return nil
	}
	return parseNvidiaSMI(string(out))
}

func parseNvidiaSMI(out string) map[string]any {
	line := strings.TrimSpace(strings.Split(strings.TrimSpace(out), "\n")[0])
	if line == "" {
		return nil
	}
	parts := strings.Split(line, ",")
	if len(parts) < 4 {
		return nil
	}
	util, err1 := strconv.ParseFloat(strings.TrimSpace(parts[0]), 64)
	usedMB, err2 := strconv.ParseFloat(strings.TrimSpace(parts[1]), 64)
	totalMB, err3 := strconv.ParseFloat(strings.TrimSpace(parts[2]), 64)
	temp, err4 := strconv.ParseFloat(strings.TrimSpace(parts[3]), 64)
	if err1 != nil || err2 != nil || err3 != nil {
		return nil
	}
	res := map[string]any{"gpu.pct": util}
	if err4 == nil {
		res["gpu.temp"] = temp
	}
	if totalMB > 0 {
		res["gpu.mem.pct"] = usedMB / totalMB * 100
		res["gpu.mem.used_gb"] = usedMB / 1024
	}
	return res
}
