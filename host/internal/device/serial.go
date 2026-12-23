package device

import (
	"context"
	"fmt"
	"sync"
	"time"

	"go.bug.st/serial"
	"go.bug.st/serial/enumerator"
)

// Espressif USB Serial/JTAG identifiers (ESP32-C3 native USB).
const (
	espVID = "303A"
	espPID = "1001"
)

// PortInfo describes a serial port for the settings UI.
type PortInfo struct {
	Name       string `json:"name"`
	IsUSB      bool   `json:"isUSB"`
	VID        string `json:"vid,omitempty"`
	PID        string `json:"pid,omitempty"`
	Product    string `json:"product,omitempty"`
	IsPassport bool   `json:"isPassport"`
}

// ListSerialPorts enumerates serial ports and marks Espressif USB Serial/JTAG ones.
func ListSerialPorts() []PortInfo {
	ports, err := enumerator.GetDetailedPortsList()
	if err != nil {
		return nil
	}
	out := make([]PortInfo, 0, len(ports))
	for _, p := range ports {
		pi := PortInfo{Name: p.Name, IsUSB: p.IsUSB, VID: p.VID, PID: p.PID, Product: p.Product}
		if p.IsUSB && equalFoldHex(p.VID, espVID) && equalFoldHex(p.PID, espPID) {
			pi.IsPassport = true
		}
		out = append(out, pi)
	}
	return out
}

func equalFoldHex(a, b string) bool {
	if len(a) != len(b) {
		return false
	}
	for i := 0; i < len(a); i++ {
		ca, cb := a[i], b[i]
		if ca >= 'a' && ca <= 'f' {
			ca -= 'a' - 'A'
		}
		if cb >= 'a' && cb <= 'f' {
			cb -= 'a' - 'A'
		}
		if ca != cb {
			return false
		}
	}
	return true
}

// FindPassportPort returns the first Espressif USB Serial/JTAG port, or "".
func FindPassportPort() string {
	for _, p := range ListSerialPorts() {
		if p.IsPassport {
			return p.Name
		}
	}
	return ""
}

// SerialLink carries frames over USB Serial/JTAG (CDC-ACM).
type SerialLink struct {
	name      string
	port      serial.Port
	wmu       sync.Mutex
	closeOnce sync.Once
}

// OpenSerial opens portName and starts reading in the background.
func OpenSerial(portName string, onBytes func([]byte), onDown func(error)) (*SerialLink, error) {
	mode := &serial.Mode{BaudRate: 115200, DataBits: 8, Parity: serial.NoParity, StopBits: serial.OneStopBit}
	port, err := serial.Open(portName, mode)
	if err != nil {
		return nil, fmt.Errorf("打开串口 %s 失败: %w", portName, err)
	}
	// Keep DTR/RTS deasserted so opening the port does not reset or trap the chip.
	_ = port.SetDTR(false)
	_ = port.SetRTS(false)
	_ = port.SetReadTimeout(serial.NoTimeout)

	l := &SerialLink{name: portName, port: port}
	go l.readLoop(onBytes, onDown)
	return l, nil
}

func (l *SerialLink) readLoop(onBytes func([]byte), onDown func(error)) {
	buf := make([]byte, 2048)
	for {
		n, err := l.port.Read(buf)
		if n > 0 {
			cp := make([]byte, n)
			copy(cp, buf[:n])
			onBytes(cp)
		}
		if err != nil {
			_ = l.Close()
			onDown(err)
			return
		}
	}
}

func (l *SerialLink) Source() Source { return SourceUSB }

func (l *SerialLink) Description() string { return "USB " + l.name }

func (l *SerialLink) SendFrame(frame []byte) error {
	l.wmu.Lock()
	defer l.wmu.Unlock()
	for len(frame) > 0 {
		n, err := l.port.Write(frame)
		if err != nil {
			return err
		}
		if n <= 0 {
			return fmt.Errorf("串口写入返回 0 字节")
		}
		frame = frame[n:]
	}
	return nil
}

func (l *SerialLink) Close() error {
	l.closeOnce.Do(func() {
		// Drop RTS before DTR so closing does not trigger the reset sequence.
		_ = l.port.SetRTS(false)
		_ = l.port.SetDTR(false)
		_ = l.port.Close()
	})
	return nil
}

// SerialConnector builds a Connector that opens the given explicit port, or
// auto-detects the Espressif USB Serial/JTAG port when portName is "auto".
func SerialConnector(portName func() string) Connector {
	return func(ctx context.Context, onBytes func([]byte), onDown func(error)) (Link, error) {
		name := "auto"
		if portName != nil {
			name = portName()
		}
		if name == "off" {
			select {
			case <-ctx.Done():
			case <-time.After(2 * time.Second):
			}
			return nil, fmt.Errorf("USB 已关闭")
		}
		if name == "" || name == "auto" {
			name = FindPassportPort()
			if name == "" {
				return nil, fmt.Errorf("未发现 Passport USB 串口")
			}
		}
		return OpenSerial(name, onBytes, onDown)
	}
}
