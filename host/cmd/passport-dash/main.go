// Command passport-dash is the Passport Dashboard host: it collects metrics,
// links to the device over USB or BLE, serves the browser configurator and
// pushes live data to the device.
package main

import (
	"context"
	"encoding/json"
	"flag"
	"fmt"
	"log"
	"net"
	"net/http"
	"os"
	"os/signal"
	"syscall"
	"time"

	"passport-dash/internal/device"
	"passport-dash/internal/metrics"
	"passport-dash/internal/server"
	"passport-dash/internal/store"
)

var version = "dash-1.0.0"

func main() {
	var (
		port      = flag.Int("port", 8765, "HTTP 监听端口")
		lan       = flag.Bool("lan", false, "监听 0.0.0.0（允许手机等局域网设备访问）")
		serialOpt = flag.String("serial", "", "串口：留空=按设置(默认 auto)，auto 自动发现，off 关闭，或指定端口名如 COM5")
		bleOpt    = flag.String("ble", "", "蓝牙：留空=按设置，auto 默认，off 关闭")
		dataHz    = flag.Float64("data-hz", 0, "数据推送频率（Hz，0=按设置）")
		dirFlag   = flag.String("dir", "", "数据目录（默认用户配置目录下的 passport-dash）")
		once      = flag.Bool("once", false, "只打印当前状态与串口列表后退出")
		showVer   = flag.Bool("version", false, "打印版本号后退出")
	)
	flag.Parse()

	if *showVer {
		fmt.Println(version)
		return
	}

	logf := log.New(os.Stdout, "", log.Ltime).Printf

	st, err := store.Open(*dirFlag)
	if err != nil {
		fmt.Fprintln(os.Stderr, "打开数据目录失败:", err)
		os.Exit(1)
	}

	if *once {
		runOnce(st)
		return
	}

	ctx, stop := signal.NotifyContext(context.Background(), os.Interrupt, syscall.SIGTERM)
	defer stop()

	col := metrics.New(logf)
	mgr := device.NewManager(logf)

	opts := server.Options{
		Store:          st,
		Metrics:        col,
		Manager:        mgr,
		Version:        version,
		SerialOverride: *serialOpt,
		BLEOverride:    *bleOpt,
		Logf:           logf,
	}
	if *dataHz > 0 {
		opts.DataHzOverride = *dataHz
	}
	srv, err := server.New(opts)
	if err != nil {
		fmt.Fprintln(os.Stderr, "初始化服务失败:", err)
		os.Exit(1)
	}

	go col.Run(ctx)
	go srv.Run(ctx)

	bind := "127.0.0.1"
	if *lan {
		bind = "0.0.0.0"
	}
	portExplicit := false
	flag.Visit(func(f *flag.Flag) {
		if f.Name == "port" {
			portExplicit = true
		}
	})
	addr := fmt.Sprintf("%s:%d", bind, *port)
	ln, err := net.Listen("tcp", addr)
	actualPort := *port
	if err != nil && !portExplicit {
		// The default port may already be taken by another service; try the
		// next few ports instead of failing when the user did not pin one.
		for p := *port + 1; p <= *port+20; p++ {
			if l2, e2 := net.Listen("tcp", fmt.Sprintf("%s:%d", bind, p)); e2 == nil {
				ln, err, actualPort = l2, nil, p
				fmt.Printf("端口 %d 已被占用，自动改用 %d\n", *port, p)
				break
			}
		}
	}
	if err != nil {
		fmt.Fprintf(os.Stderr, "监听 %s 失败: %v\n", addr, err)
		os.Exit(1)
	}
	httpSrv := &http.Server{
		Addr:              fmt.Sprintf("%s:%d", bind, actualPort),
		Handler:           srv.Handler(),
		ReadHeaderTimeout: 10 * time.Second,
	}

	fmt.Printf("Passport Dashboard %s\n", version)
	fmt.Printf("数据目录: %s\n", st.Dir())
	fmt.Printf("本机访问: http://127.0.0.1:%d/\n", actualPort)
	if *lan {
		for _, ip := range lanIPs() {
			fmt.Printf("局域网访问（手机/其他电脑）: http://%s:%d/\n", ip, actualPort)
		}
	} else {
		fmt.Println("提示: 当前仅监听本机；手机访问请加 --lan 参数")
	}
	if p := device.FindPassportPort(); p != "" {
		fmt.Printf("已发现 Passport 串口: %s\n", p)
	} else {
		fmt.Println("未发现 Passport USB 串口（可通过数据线连接，或使用蓝牙）")
	}

	done := make(chan struct{})
	go func() {
		if err := httpSrv.Serve(ln); err != nil && err != http.ErrServerClosed {
			fmt.Fprintln(os.Stderr, "HTTP 服务异常退出:", err)
		}
		close(done)
	}()

	<-ctx.Done()
	fmt.Println("\n正在退出…")
	shutdownCtx, cancel := context.WithTimeout(context.Background(), 3*time.Second)
	defer cancel()
	_ = httpSrv.Shutdown(shutdownCtx)
	<-done
}

func runOnce(st *store.Store) {
	type out struct {
		Version  string              `json:"version"`
		Dir      string              `json:"dir"`
		Ports    []device.PortInfo   `json:"ports"`
		Passport string              `json:"passportPort"`
		Settings store.Settings      `json:"settings"`
		Applied  string              `json:"appliedHash"`
		HasDraft bool                `json:"hasDraft"`
		Scenes   int                 `json:"scenes"`
		Assets   []store.AssetRecord `json:"assets"`
	}
	o := out{Version: version, Dir: st.Dir(), Ports: device.ListSerialPorts(), Passport: device.FindPassportPort()}
	if o.Ports == nil {
		o.Ports = []device.PortInfo{}
	}
	st.Read(func(s *store.State) {
		o.Settings = s.Settings
		o.Applied = s.AppliedHash
		o.HasDraft = s.Draft != nil
		o.Scenes = len(s.Scenes)
		o.Assets = append([]store.AssetRecord(nil), s.Assets...)
	})
	if o.Assets == nil {
		o.Assets = []store.AssetRecord{}
	}
	b, _ := json.MarshalIndent(o, "", "  ")
	fmt.Println(string(b))
}

func lanIPs() []string {
	var out []string
	addrs, err := net.InterfaceAddrs()
	if err != nil {
		return out
	}
	for _, a := range addrs {
		ipn, ok := a.(*net.IPNet)
		if !ok || ipn.IP.IsLoopback() {
			continue
		}
		ip4 := ipn.IP.To4()
		if ip4 == nil || ip4.IsLinkLocalUnicast() {
			continue
		}
		out = append(out, ip4.String())
	}
	return out
}
