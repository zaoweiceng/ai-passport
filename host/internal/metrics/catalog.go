// Package metrics collects host metrics (CPU, memory, GPU, disk, network,
// processes, clock, foreground app) for the Passport dashboard.
package metrics

import "passport-dash/internal/model"

// Catalog returns the metrics that widgets can bind to.
func Catalog() []model.MetricDescriptor {
	return []model.MetricDescriptor{
		{Key: "cpu.pct", Label: "CPU 占用", Group: "处理器", Unit: "%", Kind: "num"},
		{Key: "mem.pct", Label: "内存占用", Group: "处理器", Unit: "%", Kind: "num"},
		{Key: "mem.used_gb", Label: "内存已用", Group: "处理器", Unit: "GB", Kind: "num"},
		{Key: "gpu.pct", Label: "GPU 占用", Group: "显卡", Unit: "%", Kind: "num"},
		{Key: "gpu.mem.pct", Label: "显存占用", Group: "显卡", Unit: "%", Kind: "num"},
		{Key: "gpu.mem.used_gb", Label: "显存已用", Group: "显卡", Unit: "GB", Kind: "num"},
		{Key: "gpu.temp", Label: "GPU 温度", Group: "显卡", Unit: "°C", Kind: "num"},
		{Key: "disk.free_gb", Label: "磁盘剩余", Group: "存储与网络", Unit: "GB", Kind: "num"},
		{Key: "disk.used_pct", Label: "磁盘占用", Group: "存储与网络", Unit: "%", Kind: "num"},
		{Key: "net.up", Label: "上传速率", Group: "存储与网络", Unit: "KB/s", Kind: "num"},
		{Key: "net.down", Label: "下载速率", Group: "存储与网络", Unit: "KB/s", Kind: "num"},
		{Key: "top.proc", Label: "占用最高进程", Group: "进程与前台", Unit: "", Kind: "str"},
		{Key: "top.cpu", Label: "最高进程占用", Group: "进程与前台", Unit: "%", Kind: "num"},
		{Key: "foreground.app", Label: "前台应用", Group: "进程与前台", Unit: "", Kind: "str"},
		{Key: "clock.time", Label: "当前时间", Group: "时间与主机", Unit: "", Kind: "str"},
		{Key: "clock.date", Label: "日期", Group: "时间与主机", Unit: "", Kind: "str"},
		{Key: "host.name", Label: "主机名", Group: "时间与主机", Unit: "", Kind: "str"},
		{Key: "host.user", Label: "用户名", Group: "时间与主机", Unit: "", Kind: "str"},
	}
}
