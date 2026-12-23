package device

import (
	"encoding/json"
	"strings"
	"testing"

	"passport-dash/internal/model"
	"passport-dash/internal/protocol"
)

func TestRoundMetric(t *testing.T) {
	cases := map[float64]float64{1.24: 1.2, 1.25: 1.3, 1.26: 1.3, -1.25: -1.3, 0: 0, 99.96: 100}
	for in, want := range cases {
		if got := roundMetric(in); got != want {
			t.Errorf("roundMetric(%v) = %v, want %v", in, got, want)
		}
	}
}

func TestBuildDataMessageFiltersAndRounds(t *testing.T) {
	longKey := strings.Repeat("k", model.MaxMetricBytes+1)
	longStr := strings.Repeat("字", 30) // 90 bytes, above the 47-byte value limit
	msg := buildDataMessage(map[string]any{
		"cpu.pct":  12.345,
		"mem.pct":  55,
		"top.proc": longStr,
		longKey:    1.0,
		"":         2.0,
		"weird":    []int{1, 2},
		"flag":     true,
	})
	if msg == nil {
		t.Fatal("message unexpectedly nil")
	}
	var decoded struct {
		T  string         `json:"t"`
		TS int64          `json:"ts"`
		V  map[string]any `json:"v"`
	}
	if err := json.Unmarshal(msg, &decoded); err != nil {
		t.Fatalf("decode: %v", err)
	}
	if decoded.T != "data" || decoded.TS <= 0 {
		t.Fatalf("bad envelope: %+v", decoded)
	}
	if decoded.V["cpu.pct"] != 12.3 || decoded.V["mem.pct"] != 55.0 {
		t.Fatalf("values not rounded: %#v", decoded.V)
	}
	if s, _ := decoded.V["top.proc"].(string); len(s) > model.MaxValueStrBytes || !strings.HasPrefix(s, "字") {
		t.Fatalf("string not trimmed: %q (%d bytes)", s, len(s))
	}
	for _, k := range []string{longKey, "", "weird"} {
		if _, ok := decoded.V[k]; ok {
			t.Errorf("key %q should have been dropped", k)
		}
	}
	if decoded.V["flag"] != true {
		t.Errorf("bool value lost")
	}
	if len(msg) > protocol.MaxPayload {
		t.Fatalf("message too large: %d", len(msg))
	}
}

func TestBuildDataMessageTooLarge(t *testing.T) {
	vals := map[string]any{}
	for i := 0; i < model.MaxMetrics; i++ {
		key := "k" + strings.Repeat("x", 10) + string(rune('a'+i%26)) + string(rune('a'+i/26))
		vals[key] = strings.Repeat("字", 15) // 45 bytes
	}
	msg := buildDataMessage(vals)
	if msg == nil {
		return // either trimmed or rejected is acceptable; nil means it did not fit
	}
	if len(msg) > protocol.MaxPayload {
		t.Fatalf("message exceeds max payload: %d", len(msg))
	}
}

func TestReplyMatcher(t *testing.T) {
	m := replyMatcher("asset.end", "asset.end")
	if !m(map[string]any{"t": "asset.end"}) {
		t.Error("should match ok type")
	}
	if !m(map[string]any{"t": "nack", "ref": "asset.end"}) {
		t.Error("should match nack ref")
	}
	if m(map[string]any{"t": "nack", "ref": "other"}) {
		t.Error("must not match other nack ref")
	}
	if m(map[string]any{"t": "ack"}) {
		t.Error("must not match unrelated type")
	}
}
