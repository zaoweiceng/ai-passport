package metrics

import (
	"context"
	"math"
	"os"
	"os/user"
	"runtime"
	"sync"
	"time"

	"github.com/shirou/gopsutil/v4/cpu"
	"github.com/shirou/gopsutil/v4/disk"
	"github.com/shirou/gopsutil/v4/mem"
	"github.com/shirou/gopsutil/v4/net"
	"github.com/shirou/gopsutil/v4/process"
)

// Collector polls host metrics and keeps the latest snapshot.
type Collector struct {
	mu   sync.RWMutex
	vals map[string]any

	netMu     sync.Mutex
	prevSent  uint64
	prevRecv  uint64
	prevNetAt time.Time

	procMu     sync.Mutex
	prevProc   map[int32]float64
	prevProcAt time.Time

	logf  func(format string, args ...any)
	ticks int
}

// New creates a collector; logf may be nil. Call Run to start polling.
func New(logf func(string, ...any)) *Collector {
	if logf == nil {
		logf = func(string, ...any) {}
	}
	c := &Collector{vals: map[string]any{}, logf: logf}
	host, _ := os.Hostname()
	if host != "" {
		c.vals["host.name"] = host
	}
	if u, err := user.Current(); err == nil && u.Username != "" {
		c.vals["host.user"] = shortUser(u.Username)
	} else if u := os.Getenv("USERNAME"); u != "" {
		c.vals["host.user"] = u
	} else if u := os.Getenv("USER"); u != "" {
		c.vals["host.user"] = u
	}
	// Prime CPU sampling so the first visible value is measured over an interval.
	_, _ = cpu.Percent(0, false)
	return c
}

func shortUser(u string) string {
	for i := len(u) - 1; i >= 0; i-- {
		if u[i] == '\\' || u[i] == '/' {
			return u[i+1:]
		}
	}
	return u
}

// Snapshot returns a copy of the latest metric values.
func (c *Collector) Snapshot() map[string]any {
	c.mu.RLock()
	defer c.mu.RUnlock()
	out := make(map[string]any, len(c.vals))
	for k, v := range c.vals {
		out[k] = v
	}
	return out
}

func (c *Collector) set(key string, v any) {
	c.mu.Lock()
	c.vals[key] = v
	c.mu.Unlock()
}

// Run polls until ctx is cancelled.
func (c *Collector) Run(ctx context.Context) {
	t := time.NewTicker(time.Second)
	defer t.Stop()
	c.step()
	for {
		select {
		case <-ctx.Done():
			return
		case <-t.C:
			c.step()
		}
	}
}

func (c *Collector) step() {
	c.ticks++
	c.collectCPU()
	c.collectMem()
	c.collectDisk()
	c.collectNet()
	c.collectClock()
	if c.ticks == 1 || c.ticks%2 == 1 {
		c.collectTopProc()
		if fg := foregroundApp(); fg != "" {
			c.set("foreground.app", fg)
		}
		for k, v := range readGPU() {
			c.set(k, v)
		}
	}
}

func (c *Collector) collectCPU() {
	if pct, err := cpu.Percent(0, false); err == nil && len(pct) > 0 {
		c.set("cpu.pct", clampPct(pct[0]))
	}
}

func (c *Collector) collectMem() {
	if vm, err := mem.VirtualMemory(); err == nil && vm != nil {
		c.set("mem.pct", clampPct(vm.UsedPercent))
		c.set("mem.used_gb", round1(float64(vm.Used)/(1024*1024*1024)))
	}
}

func (c *Collector) collectDisk() {
	path := "/"
	if runtime.GOOS == "windows" {
		drive := os.Getenv("SystemDrive")
		if drive == "" {
			drive = "C:"
		}
		path = drive + `\`
	}
	if du, err := disk.Usage(path); err == nil && du != nil {
		c.set("disk.free_gb", round1(float64(du.Free)/(1024*1024*1024)))
		c.set("disk.used_pct", clampPct(du.UsedPercent))
	}
}

func (c *Collector) collectNet() {
	counters, err := net.IOCounters(false)
	if err != nil || len(counters) == 0 {
		return
	}
	sent := counters[0].BytesSent
	recv := counters[0].BytesRecv
	now := time.Now()
	c.netMu.Lock()
	if !c.prevNetAt.IsZero() {
		dt := now.Sub(c.prevNetAt).Seconds()
		if dt > 0 {
			if sent >= c.prevSent {
				c.set("net.up", round1(float64(sent-c.prevSent)/1024/dt))
			}
			if recv >= c.prevRecv {
				c.set("net.down", round1(float64(recv-c.prevRecv)/1024/dt))
			}
		}
	}
	c.prevSent, c.prevRecv, c.prevNetAt = sent, recv, now
	c.netMu.Unlock()
}

var weekdays = [...]string{"周日", "周一", "周二", "周三", "周四", "周五", "周六"}

func (c *Collector) collectClock() {
	now := time.Now()
	c.set("clock.time", now.Format("15:04"))
	c.set("clock.date", now.Format("01-02")+" "+weekdays[now.Weekday()])
}

func (c *Collector) collectTopProc() {
	procs, err := process.Processes()
	if err != nil {
		return
	}
	now := time.Now()
	cur := make(map[int32]float64, len(procs))
	for _, p := range procs {
		ts, err := p.Times()
		if err != nil {
			continue
		}
		cur[p.Pid] = ts.User + ts.System
	}
	c.procMu.Lock()
	prev := c.prevProc
	prevAt := c.prevProcAt
	c.prevProc = cur
	c.prevProcAt = now
	c.procMu.Unlock()
	if prevAt.IsZero() {
		return
	}
	dt := now.Sub(prevAt).Seconds()
	if dt <= 0 {
		return
	}
	var bestPid int32
	var bestPct float64
	for pid, total := range cur {
		old, ok := prev[pid]
		if !ok || total < old {
			continue
		}
		pct := (total - old) / dt * 100
		if pct > bestPct {
			bestPct = pct
			bestPid = pid
		}
	}
	if bestPid == 0 || bestPct < 0.05 {
		return
	}
	p, err := process.NewProcess(bestPid)
	if err != nil {
		return
	}
	name, err := p.Name()
	if err != nil || name == "" {
		return
	}
	c.set("top.proc", name)
	c.set("top.cpu", round1(math.Min(bestPct, 9999)))
}

func clampPct(v float64) float64 {
	if v < 0 {
		return 0
	}
	if v > 100 {
		return 100
	}
	return round1(v)
}

func round1(v float64) float64 {
	return math.Round(v*10) / 10
}
