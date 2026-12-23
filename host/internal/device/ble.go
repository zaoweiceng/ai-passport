package device

import (
	"context"
	"errors"
	"fmt"
	"sync"
	"time"

	"github.com/go-ole/go-ole"
	"tinygo.org/x/bluetooth"
)

// enableBLEAdapter initialises the BLE adapter. On Windows tinygo calls
// ole.RoInitialize, which reports S_FALSE (HRESULT 1, "already initialised on
// this thread") as an error through go-ole; treat that as success.
func enableBLEAdapter(a *bluetooth.Adapter) error {
	err := a.Enable()
	if err == nil {
		return nil
	}
	var oe *ole.OleError
	if errors.As(err, &oe) && oe.Code() == 1 {
		return nil
	}
	return err
}

const (
	bleDeviceName = "Passport-Dash"
	bleSvcUUIDStr = "6b1d0000-9c3a-4e21-a5f0-0d1e2f3a4b5c"
	bleRxUUIDStr  = "6b1d0001-9c3a-4e21-a5f0-0d1e2f3a4b5c"
	bleTxUUIDStr  = "6b1d0002-9c3a-4e21-a5f0-0d1e2f3a4b5c"
)

// BLELink carries frames over the open GATT service (RX write / TX notify).
type BLELink struct {
	dev      bluetooth.Device
	rx       bluetooth.DeviceCharacteristic
	desc     string
	mtu      int
	wmu      sync.Mutex
	stopOnce sync.Once
	stopCh   chan struct{}
}

// OpenBLE scans for a Passport device and connects to it.
func OpenBLE(ctx context.Context, scanTimeout time.Duration, onBytes func([]byte), onDown func(error)) (*BLELink, error) {
	svcUUID, err := bluetooth.ParseUUID(bleSvcUUIDStr)
	if err != nil {
		return nil, err
	}
	rxUUID, err := bluetooth.ParseUUID(bleRxUUIDStr)
	if err != nil {
		return nil, err
	}
	txUUID, err := bluetooth.ParseUUID(bleTxUUIDStr)
	if err != nil {
		return nil, err
	}

	adapter := bluetooth.DefaultAdapter
	if err := enableBLEAdapter(adapter); err != nil {
		return nil, fmt.Errorf("蓝牙不可用: %w", err)
	}

	scanCtx, cancel := context.WithTimeout(ctx, scanTimeout)
	defer cancel()
	found := make(chan bluetooth.ScanResult, 1)
	scanErr := make(chan error, 1)
	go func() {
		err := adapter.Scan(func(a *bluetooth.Adapter, r bluetooth.ScanResult) {
			if r.LocalName() == bleDeviceName || r.HasServiceUUID(svcUUID) {
				select {
				case found <- r:
				default:
				}
				_ = a.StopScan()
			}
		})
		select {
		case scanErr <- err:
		default:
		}
	}()

	var res bluetooth.ScanResult
	foundOK := false
	select {
	case res = <-found:
		foundOK = true
	case err := <-scanErr:
		if err != nil {
			return nil, fmt.Errorf("BLE 扫描失败: %w", err)
		}
	case <-scanCtx.Done():
		_ = adapter.StopScan()
		if ctx.Err() != nil {
			return nil, ctx.Err()
		}
		return nil, errors.New("未发现 Passport 蓝牙设备")
	}
	if !foundOK {
		return nil, errors.New("未发现 Passport 蓝牙设备")
	}
	_ = adapter.StopScan()

	dev, err := adapter.Connect(res.Address, bluetooth.ConnectionParams{})
	if err != nil {
		return nil, fmt.Errorf("BLE 连接失败: %w", err)
	}
	svcs, err := dev.DiscoverServices([]bluetooth.UUID{svcUUID})
	if err != nil || len(svcs) == 0 {
		_ = dev.Disconnect()
		if err == nil {
			err = errors.New("未找到服务")
		}
		return nil, fmt.Errorf("BLE 服务发现失败: %w", err)
	}
	chars, err := svcs[0].DiscoverCharacteristics([]bluetooth.UUID{rxUUID, txUUID})
	if err != nil {
		_ = dev.Disconnect()
		return nil, fmt.Errorf("BLE 特征发现失败: %w", err)
	}
	var rx, tx *bluetooth.DeviceCharacteristic
	for i := range chars {
		u := chars[i].UUID()
		if u == rxUUID {
			rx = &chars[i]
		} else if u == txUUID {
			tx = &chars[i]
		}
	}
	if rx == nil || tx == nil {
		_ = dev.Disconnect()
		return nil, errors.New("BLE 特征不完整，设备固件可能不匹配")
	}

	link := &BLELink{
		dev:    dev,
		rx:     *rx,
		desc:   "BLE " + res.Address.String(),
		mtu:    23,
		stopCh: make(chan struct{}),
	}
	if m, err := tx.GetMTU(); err == nil && m >= 23 {
		link.mtu = int(m)
	}
	if err := tx.EnableNotifications(func(buf []byte) {
		cp := make([]byte, len(buf))
		copy(cp, buf)
		onBytes(cp)
	}); err != nil {
		_ = dev.Disconnect()
		return nil, fmt.Errorf("BLE 订阅通知失败: %w", err)
	}
	go link.monitor(onDown)
	return link, nil
}

func (l *BLELink) monitor(onDown func(error)) {
	t := time.NewTicker(1500 * time.Millisecond)
	defer t.Stop()
	for {
		select {
		case <-l.stopCh:
			return
		case <-t.C:
			ok, err := l.dev.Connected()
			if err != nil || !ok {
				_ = l.Close()
				if err == nil {
					err = errors.New("BLE 连接已断开")
				}
				onDown(err)
				return
			}
		}
	}
}

func (l *BLELink) Source() Source { return SourceBLE }

func (l *BLELink) Description() string { return l.desc }

func (l *BLELink) SendFrame(frame []byte) error {
	l.wmu.Lock()
	defer l.wmu.Unlock()
	chunk := l.mtu - 3
	if chunk < 20 {
		chunk = 20
	}
	if chunk > 240 {
		chunk = 240
	}
	for off := 0; off < len(frame); {
		end := off + chunk
		if end > len(frame) {
			end = len(frame)
		}
		part := frame[off:end]
		var err error
		for attempt := 0; attempt < 40; attempt++ {
			var n int
			n, err = l.rx.Write(part)
			if err == nil && n == len(part) {
				break
			}
			if err == nil {
				err = fmt.Errorf("BLE 写入不完整")
			}
			time.Sleep(40 * time.Millisecond)
		}
		if err != nil {
			return fmt.Errorf("BLE 写入失败: %w", err)
		}
		off = end
	}
	return nil
}

func (l *BLELink) Close() error {
	l.stopOnce.Do(func() {
		close(l.stopCh)
		_ = l.dev.Disconnect()
	})
	return nil
}

// BLEConnector builds a Connector that scans and connects over BLE.
func BLEConnector(enabled func() bool, scanTimeout time.Duration) Connector {
	return func(ctx context.Context, onBytes func([]byte), onDown func(error)) (Link, error) {
		if enabled != nil && !enabled() {
			select {
			case <-ctx.Done():
			case <-time.After(2 * time.Second):
			}
			return nil, errors.New("BLE 已关闭")
		}
		return OpenBLE(ctx, scanTimeout, onBytes, onDown)
	}
}
