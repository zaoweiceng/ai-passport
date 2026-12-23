package scenes

import "testing"

func TestValidate(t *testing.T) {
	ok := Rule{Name: "高负载", Match: "all", Conditions: []Condition{{Metric: "gpu.pct", Op: "gt", Value: 80}}, Page: 1}
	if err := Validate(ok); err != nil {
		t.Fatalf("valid rule rejected: %v", err)
	}
	bad := []Rule{
		{Name: "", Conditions: []Condition{{Metric: "gpu.pct", Op: "gt"}}},
		{Name: "x", Match: "nope", Conditions: []Condition{{Metric: "gpu.pct", Op: "gt"}}},
		{Name: "x", Conditions: nil},
		{Name: "x", Conditions: []Condition{{Metric: "", Op: "gt"}}},
		{Name: "x", Conditions: []Condition{{Metric: "gpu.pct", Op: "between"}}},
		{Name: "x", HoldSec: 4000, Conditions: []Condition{{Metric: "gpu.pct", Op: "gt"}}},
	}
	for i, r := range bad {
		if err := Validate(r); err == nil {
			t.Errorf("case %d: expected error", i)
		}
	}
}

func TestEvalCondition(t *testing.T) {
	m := map[string]any{"gpu.pct": 85.0, "top.proc": "Code.exe", "flag": "idle"}
	cases := []struct {
		c    Condition
		want bool
	}{
		{Condition{Metric: "gpu.pct", Op: "gt", Value: 80}, true},
		{Condition{Metric: "gpu.pct", Op: "gt", Value: 85}, false},
		{Condition{Metric: "gpu.pct", Op: "gte", Value: 85}, true},
		{Condition{Metric: "gpu.pct", Op: "lt", Value: 90}, true},
		{Condition{Metric: "gpu.pct", Op: "lte", Value: 85}, true},
		{Condition{Metric: "gpu.pct", Op: "eq", Value: 85}, true},
		{Condition{Metric: "gpu.pct", Op: "ne", Value: 85}, false},
		{Condition{Metric: "top.proc", Op: "contains", Text: "code"}, true},
		{Condition{Metric: "top.proc", Op: "contains", Text: "chrome"}, false},
		{Condition{Metric: "flag", Op: "eq", Text: "idle"}, true},
		{Condition{Metric: "flag", Op: "ne", Text: "idle"}, false},
		{Condition{Metric: "missing", Op: "gt", Value: 0}, false},
		{Condition{Metric: "missing", Op: "ne", Value: 0}, false},
	}
	for i, tc := range cases {
		if got := EvalCondition(tc.c, m); got != tc.want {
			t.Errorf("case %d (%+v): got %v want %v", i, tc.c, got, tc.want)
		}
	}
}

func TestRuleMatches(t *testing.T) {
	m := map[string]any{"cpu.pct": 90.0, "gpu.pct": 10.0}
	all := Rule{Name: "all", Match: "all", Conditions: []Condition{
		{Metric: "cpu.pct", Op: "gt", Value: 80},
		{Metric: "gpu.pct", Op: "gt", Value: 80},
	}}
	if RuleMatches(all, m) {
		t.Error("all-match rule should not match")
	}
	any := all
	any.Match = "any"
	if !RuleMatches(any, m) {
		t.Error("any-match rule should match")
	}
	empty := Rule{Name: "empty", Match: "all"}
	if RuleMatches(empty, m) {
		t.Error("rule without conditions should not match")
	}
}

func TestPageIndexAndEvaluate(t *testing.T) {
	ids := []string{"overview", "perf", "guide"}
	if got := PageIndex(Rule{PageID: "guide", Page: 0}, ids); got != 2 {
		t.Errorf("PageID resolution: got %d", got)
	}
	if got := PageIndex(Rule{PageID: "gone", Page: 1}, ids); got != 1 {
		t.Errorf("fallback to numeric page: got %d", got)
	}
	if got := PageIndex(Rule{Page: -3}, ids); got != 0 {
		t.Errorf("negative page clamp: got %d", got)
	}
	rules := []Rule{
		{ID: "off", Enabled: false, Name: "off", Match: "all", Conditions: []Condition{{Metric: "cpu.pct", Op: "gt", Value: 1}}, Page: 0},
		{ID: "low", Enabled: true, Name: "low", Match: "all", Conditions: []Condition{{Metric: "cpu.pct", Op: "gt", Value: 50}}, Page: 1},
		{ID: "high", Enabled: true, Name: "high", Match: "all", Conditions: []Condition{{Metric: "cpu.pct", Op: "gt", Value: 80}}, Page: 2},
	}
	if got := Evaluate(rules, map[string]any{"cpu.pct": 90.0}); got != 1 {
		t.Errorf("first enabled matching rule wins, got %d", got)
	}
	if got := Evaluate(rules, map[string]any{"cpu.pct": 10.0}); got != -1 {
		t.Errorf("no match expected, got %d", got)
	}
}
