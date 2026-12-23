// Package scenes implements host-side page rules: when metric conditions match,
// the host asks the device to switch to a page immediately (priority: manual key
// > host command > scene rule > timed rotation on the device).
package scenes

import (
	"fmt"
	"strings"
)

// Condition compares one metric against a value.
type Condition struct {
	Metric string  `json:"metric"`
	Op     string  `json:"op"` // gt, gte, lt, lte, eq, ne, contains
	Value  float64 `json:"value,omitempty"`
	Text   string  `json:"text,omitempty"`
}

// Rule maps matching conditions to a page.
type Rule struct {
	ID         string      `json:"id"`
	Name       string      `json:"name"`
	Enabled    bool        `json:"enabled"`
	Match      string      `json:"match"` // all | any
	Conditions []Condition `json:"conditions"`
	Page       int         `json:"page"`
	PageID     string      `json:"pageId,omitempty"`
	HoldSec    int         `json:"holdSec,omitempty"`
}

var validOps = map[string]bool{
	"gt": true, "gte": true, "lt": true, "lte": true, "eq": true, "ne": true, "contains": true,
}

// Validate checks a rule's shape.
func Validate(r Rule) error {
	if strings.TrimSpace(r.Name) == "" {
		return fmt.Errorf("规则名称不能为空")
	}
	if r.Match != "" && r.Match != "all" && r.Match != "any" {
		return fmt.Errorf("匹配方式只能为 all 或 any")
	}
	if len(r.Conditions) == 0 {
		return fmt.Errorf("至少需要一个条件")
	}
	for i, c := range r.Conditions {
		if strings.TrimSpace(c.Metric) == "" {
			return fmt.Errorf("条件 %d 缺少指标", i+1)
		}
		if !validOps[c.Op] {
			return fmt.Errorf("条件 %d 的比较方式不支持: %s", i+1, c.Op)
		}
	}
	if r.HoldSec < 0 || r.HoldSec > 3600 {
		return fmt.Errorf("保持时间需在 0~3600 秒之间")
	}
	return nil
}

func metricNumber(metrics map[string]any, key string) (float64, bool) {
	v, ok := metrics[key]
	if !ok || v == nil {
		return 0, false
	}
	switch x := v.(type) {
	case float64:
		return x, true
	case float32:
		return float64(x), true
	case int:
		return float64(x), true
	case int64:
		return float64(x), true
	case uint64:
		return float64(x), true
	default:
		return 0, false
	}
}

func metricString(metrics map[string]any, key string) (string, bool) {
	v, ok := metrics[key]
	if !ok || v == nil {
		return "", false
	}
	s, ok := v.(string)
	return s, ok
}

// EvalCondition evaluates a single condition against the latest metrics.
func EvalCondition(c Condition, metrics map[string]any) bool {
	if c.Op == "contains" || (c.Op == "eq" || c.Op == "ne") && c.Text != "" {
		s, ok := metricString(metrics, c.Metric)
		if !ok {
			return false
		}
		switch c.Op {
		case "contains":
			return strings.Contains(strings.ToLower(s), strings.ToLower(c.Text))
		case "eq":
			return strings.EqualFold(s, c.Text)
		case "ne":
			return !strings.EqualFold(s, c.Text)
		}
		return false
	}
	n, ok := metricNumber(metrics, c.Metric)
	if !ok {
		return false
	}
	switch c.Op {
	case "gt":
		return n > c.Value
	case "gte":
		return n >= c.Value
	case "lt":
		return n < c.Value
	case "lte":
		return n <= c.Value
	case "eq":
		return n == c.Value
	case "ne":
		return n != c.Value
	}
	return false
}

// RuleMatches reports whether a rule's conditions match the metrics.
func RuleMatches(r Rule, metrics map[string]any) bool {
	if len(r.Conditions) == 0 {
		return false
	}
	if r.Match == "any" {
		for _, c := range r.Conditions {
			if EvalCondition(c, metrics) {
				return true
			}
		}
		return false
	}
	for _, c := range r.Conditions {
		if !EvalCondition(c, metrics) {
			return false
		}
	}
	return true
}

// PageIndex resolves the target page of a rule against the applied config's page IDs.
func PageIndex(r Rule, pageIDs []string) int {
	if r.PageID != "" {
		for i, id := range pageIDs {
			if id == r.PageID {
				return i
			}
		}
	}
	if r.Page < 0 {
		return 0
	}
	return r.Page
}

// Evaluate returns the index of the first enabled matching rule, or -1.
func Evaluate(rules []Rule, metrics map[string]any) int {
	for i, r := range rules {
		if !r.Enabled {
			continue
		}
		if RuleMatches(r, metrics) {
			return i
		}
	}
	return -1
}
