/* Passport Dashboard configurator (vanilla JS, no build step) */
'use strict';

const $ = (s, el = document) => el.querySelector(s);
const $$ = (s, el = document) => Array.from(el.querySelectorAll(s));
const clone = (o) => JSON.parse(JSON.stringify(o));
const clamp = (v, a, b) => Math.min(b, Math.max(a, v));
const round = (v) => Math.round(v);
const esc = (s) => String(s ?? '').replace(/[&<>"']/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]));

// The real LCD looks rough when content touches its edge, so widgets always keep
// a small blank margin on all four sides (the firmware and host clamp the same area).
// Logical canvas size swaps between portrait 240x320 and landscape 320x240 depending
// on the configured screen orientation (settings.orient, degrees clockwise).
const SCREEN_W = 240, SCREEN_H = 320, PAD = 3, ORIENTS = [0, 90, 180, 270];
const LIM = {
  MINW: 8, MINH: 8,
  MAX_PAGES: 8, MAX_WIDGETS_PAGE: 16, MAX_WIDGETS_TOTAL: 32, MAX_CONFIG_BYTES: 5120,
};

function orientOf(cfg = S.cfg) {
  const o = Number(cfg && cfg.settings && cfg.settings.orient);
  return ORIENTS.includes(o) ? o : 0;
}
function screenW(cfg = S.cfg) { const o = orientOf(cfg); return (o === 90 || o === 270) ? SCREEN_H : SCREEN_W; }
function screenH(cfg = S.cfg) { const o = orientOf(cfg); return (o === 90 || o === 270) ? SCREEN_W : SCREEN_H; }
function orientLabel(o) {
  return o === 90 ? '横屏 90°' : o === 180 ? '竖屏翻转 180°' : o === 270 ? '横屏翻转 270°' : '竖屏 0°';
}

// Clamp a widget so its full box stays inside the safe area (size first, then position).
function fitWidget(w, cfg = S.cfg) {
  const sw = screenW(cfg), sh = screenH(cfg);
  w.w = clamp(Math.round(Number(w.w) || LIM.MINW), LIM.MINW, sw - 2 * PAD);
  w.h = clamp(Math.round(Number(w.h) || LIM.MINH), LIM.MINH, sh - 2 * PAD);
  w.x = clamp(Math.round(Number(w.x) || 0), PAD, sw - PAD - w.w);
  w.y = clamp(Math.round(Number(w.y) || 0), PAD, sh - PAD - w.h);
  return w;
}

function sanitizeCfg(cfg) {
  if (!cfg) return cfg;
  if (!cfg.settings) cfg.settings = {};
  const o = Number(cfg.settings.orient);
  cfg.settings.orient = ORIENTS.includes(o) ? o : 0;
  if (Array.isArray(cfg.pages)) {
    cfg.pages.forEach((p) => { if (p && Array.isArray(p.widgets)) p.widgets.forEach((w) => fitWidget(w, cfg)); });
  }
  return cfg;
}

function rotateOrient() {
  if (!S.cfg) return;
  const next = (orientOf() + 90) % 360;
  // Switching the screen orientation only swaps the canvas (240x320 <-> 320x240).
  // Widgets keep their own upright orientation and size; sanitizeCfg() pulls any
  // widget that falls outside the new safe area back inside, then the designer
  // rearranges the page for the new shape.
  S.cfg.settings = S.cfg.settings || {};
  S.cfg.settings.orient = next;
  sanitizeCfg(S.cfg);
  changed({ props: true });
  requestAnimationFrame(() => { if (S.zoomAuto) fitZoom(); else syncZoomBox(); });
  toast('屏幕方向：' + orientLabel(next) + ' · ' + screenW() + '×' + screenH());
}

function renderOrientBtn() {
  const b = $('#btnOrient');
  if (!b || !S.cfg) return;
  b.textContent = '方向：' + orientLabel(orientOf());
  b.title = '点击顺时针旋转屏幕方向（当前 ' + screenW() + '×' + screenH() + '）。只切换画布方向，组件保持正向与原尺寸，超出 3px 安全区的会自动收回画布内';
}

const TYPES = [
  { t: 'gauge', name: '仪表盘', ico: '◴', hint: '环形/半圆仪表，显示百分比或自定义范围数值' },
  { t: 'bar', name: '进度条', ico: '▬', hint: '横向进度条，带标题与读数' },
  { t: 'stat', name: '数值', ico: '#', hint: '大号数字卡片，自动适配字号' },
  { t: 'text', name: '文本', ico: '文', hint: '静态文本或绑定指标的文本，支持换行' },
  { t: 'spark', name: '趋势图', ico: '∿', hint: '最近 32 个采样点的折线趋势' },
  { t: 'clock', name: '时钟', ico: '◷', hint: '显示时间指标，底部显示日期或标题' },
  { t: 'sticker', name: '贴图', ico: '▣', hint: '显示已上传的贴图图片（自动拉伸）' },
];
const TYPE_NAME = Object.fromEntries(TYPES.map((x) => [x.t, x.name]));
const TYPE_ICO = Object.fromEntries(TYPES.map((x) => [x.t, x.ico]));

const MOCK_METRICS = {
  'cpu.pct': 42, 'mem.pct': 63.5, 'mem.used_gb': 10.2, 'gpu.pct': 57, 'gpu.mem.pct': 41,
  'gpu.mem.used_gb': 3.3, 'gpu.temp': 62, 'disk.free_gb': 210.4, 'disk.used_pct': 72.1,
  'net.up': 12.5, 'net.down': 88.3, 'top.proc': 'chrome', 'top.cpu': 23.4,
  'foreground.app': 'Code', 'clock.time': '14:05', 'clock.date': '12-19 周五',
  'host.name': 'DESKTOP-PASSPORT', 'host.user': 'user',
};

const S = {
  state: null,      // /api/state payload
  cfg: null,        // working draft config
  pageIdx: 0,
  sel: null,        // selected widget id
  tab: 'design',
  live: null,
  metrics: Object.assign({}, MOCK_METRICS),
  liveAt: 0,
  dataBadgeLive: false,
  dirty: false,
  saveTimer: null,
  saveChain: Promise.resolve(),
  spark: {},        // "pageId/wid" -> [32 ratios 0..1000]
  zoom: 1.6,
  zoomAuto: true,
  tokens: null,
  assets: {},       // id -> record
  rules: [],        // editable scene rules
  settings: null,   // editable host settings
  drag: null,
  guides: [],       // active snap guide lines during drag
  snap: (() => { try { return localStorage.getItem('pdash.snap') !== '0'; } catch (e) { return true; } })(),
  wsOk: false,
  busyBtn: false,
  deviceStatus: {},
};

window.S = S;

/* ------------------------------------------------------------------ utils */

function metricOf(key) {
  if (!key) return null;
  const m = S.metrics || {};
  if (!(key in m)) return null;
  const v = m[key];
  if (typeof v === 'number') return { isStr: false, num: v };
  if (typeof v === 'string') return { isStr: true, str: v };
  return null;
}

function fmtNum(v) {
  if (typeof v !== 'number' || !isFinite(v)) return '--';
  const a = Math.abs(v);
  if (a >= 100) return String(Math.round(v));
  let r = Math.round(v * 10) / 10;
  if (Math.abs(r) < 0.05) r = 0;
  if (Math.abs(r - Math.round(r)) < 0.05) return String(Math.round(r));
  return r.toFixed(1);
}

function formatValue(w) {
  const m = metricOf(w.metric);
  if (!m) return '--';
  if (m.isStr) return m.str;
  const n = fmtNum(m.num);
  if (!w.unit) return n;
  if (w.unit === '%') return n + '%';
  return n + ' ' + w.unit;
}

function ratioOf(w) {
  const m = metricOf(w.metric);
  if (!m || m.isStr) return 0;
  const mn = w.min == null ? 0 : w.min;
  const mx = w.max == null ? 100 : w.max;
  if (!(mx > mn)) return 0;
  return clamp((m.num - mn) / (mx - mn), 0, 1);
}

function hexToRgb(h) {
  if (typeof h !== 'string' || !/^#[0-9a-fA-F]{6}$/.test(h)) return [0, 0, 0];
  return [parseInt(h.slice(1, 3), 16), parseInt(h.slice(3, 5), 16), parseInt(h.slice(5, 7), 16)];
}
function rgbs(c) { return 'rgb(' + c.map((v) => clamp(Math.round(v), 0, 255)).join(',') + ')'; }
function rgba(c, a) { return 'rgba(' + c.map((v) => clamp(Math.round(v), 0, 255)).join(',') + ',' + clamp(a, 0, 1).toFixed(3) + ')'; }
function mix(c1, c2, amt) {
  const a = hexToRgb(c1), b = hexToRgb(c2);
  const t = amt / 255;
  return rgbs([a[0] * t + b[0] * (1 - t), a[1] * t + b[1] * (1 - t), a[2] * t + b[2] * (1 - t)]);
}
function themeById(id) {
  const th = (S.state && S.state.themes) || [];
  return th.find((t) => t.id === id) || th[0] || { id: 'dark-glass', name: '深空玻璃', tokens: { bg: '#0B1220', card: '#16233A', text: '#EAF2FF', muted: '#8AA0BE', accent: '#38BDF8', radius: 16, border: 0, cardAlpha: 88 } };
}
function resolveTokens() {
  const th = themeById(S.cfg.theme);
  const tok = Object.assign({}, th.tokens);
  const o = S.cfg.tokens;
  if (o) {
    ['bg', 'card', 'text', 'muted', 'accent'].forEach((k) => { if (o[k]) tok[k] = o[k]; });
    ['radius', 'border', 'cardAlpha'].forEach((k) => { if (o[k] != null) tok[k] = o[k]; });
  }
  S.tokens = tok;
  return tok;
}
function page() { return S.cfg && S.cfg.pages ? S.cfg.pages[S.pageIdx] : null; }
function selWidget() {
  const p = page();
  if (!p) return null;
  return p.widgets.find((w) => w.id === S.sel) || null;
}
function defaultStyle(type) {
  return {
    accent: '', color: '', size: 'md', variant: type === 'gauge' ? 'ring' : type === 'bar' ? 'smooth' : type === 'spark' ? 'line' : '',
    align: 'left', bg: (type === 'text' || type === 'sticker') ? 'none' : 'card',
  };
}
function ensureStyle(w) {
  if (!w.style) w.style = {};
  const d = defaultStyle(w.type);
  for (const k of Object.keys(d)) if (w.style[k] == null) w.style[k] = d[k];
  if (w.opacity == null) w.opacity = 100;
  return w.style;
}

/* ------------------------------------------------------------------ api */

async function api(path, method = 'GET', body) {
  const opt = { method, headers: {} };
  if (body !== undefined) {
    opt.headers['Content-Type'] = 'application/json';
    opt.body = JSON.stringify(body);
  }
  let res;
  try {
    res = await fetch(path, opt);
  } catch (e) {
    throw new Error('无法连接主机后端（' + e.message + '）');
  }
  let data = null;
  const text = await res.text();
  if (text) { try { data = JSON.parse(text); } catch (e) { data = null; } }
  if (!res.ok || (data && data.ok === false)) {
    const err = new Error((data && data.error) || ('请求失败 HTTP ' + res.status));
    err.status = res.status;
    err.data = data;
    throw err;
  }
  return data || {};
}

let toastTimer = null;
function toast(msg, isErr = false, ms = 3200) {
  const el = $('#toast');
  el.textContent = msg;
  el.className = 'toast show ' + (isErr ? 'err' : 'ok');
  clearTimeout(toastTimer);
  toastTimer = setTimeout(() => { el.className = 'toast ' + (isErr ? 'err' : 'ok'); }, ms);
}

/* ------------------------------------------------------------------ state */

function applyState(d, opts = {}) {
  S.state = d;
  S.deviceStatus = d.deviceStatus || {};
  S.assets = {};
  (d.assets || []).forEach((a) => { S.assets[a.id] = a; });
  if (opts.resetCfg !== false) {
    S.cfg = clone(d.draft || d.defaultConfig);
    sanitizeCfg(S.cfg);
    S.rules = clone(d.scenes || []);
    S.settings = clone(d.settings || { dataHz: 1, serialPort: 'auto', ble: true });
    S.pageIdx = clamp(S.pageIdx, 0, Math.max(0, S.cfg.pages.length - 1));
    S.sel = null;
  }
  if (d.metrics) S.metrics = Object.assign({}, d.metrics);
  resolveTokens();
  renderAll();
}

async function reloadState(opts = {}) {
  const d = await api('/api/state');
  applyState(d, opts);
}

/* ------------------------------------------------------------------ preview render */

function chromeHTML(cfg, pageIdx, tok) {
  if (!cfg.settings.chrome) return '';
  const pg = cfg.pages[pageIdx] || { title: '' };
  const dev = (S.live && S.live.device) || {};
  let src = '离线';
  if (dev.connected) src = dev.source === 'ble' ? '蓝牙' : 'USB';
  const st = S.deviceStatus || {};
  const bat = typeof st.battery === 'number' ? st.battery + '%' : '';
  const base = 'position:absolute;font-size:12px;line-height:14px;color:' + tok.muted + ';';
  const SW = screenW(cfg), SH = screenH(cfg);
  let h = '';
  h += '<div style="position:absolute;left:10px;top:9px;width:6px;height:6px;border-radius:50%;background:' + tok.muted + '"></div>';
  h += '<div style="' + base + 'left:20px;top:3px;width:48px;text-align:left;white-space:nowrap;overflow:hidden">' + esc(src) + '</div>';
  h += '<div style="' + base + 'left:' + Math.round((SW - 112) / 2) + 'px;top:3px;width:112px;text-align:center;white-space:nowrap;overflow:hidden;text-overflow:ellipsis">' + esc(pg.title || '') + '</div>';
  h += '<div style="' + base + 'left:' + (SW - 62) + 'px;top:3px;width:52px;text-align:right;white-space:nowrap;overflow:hidden">' + esc(bat) + '</div>';
  const pc = cfg.pages.length;
  if (pc > 1) {
    const gap = 12;
    const x0 = SW / 2 - Math.floor((pc * gap) / 2) + Math.floor((gap - 6) / 2);
    for (let i = 0; i < pc; i++) {
      h += '<div style="position:absolute;left:' + (x0 + i * gap) + 'px;top:' + (SH - 13) + 'px;width:6px;height:6px;border-radius:50%;background:' + (i === pageIdx ? tok.accent : tok.muted) + '"></div>';
    }
  }
  return h;
}

function arcPoints(side, arcW) {
  const r = Math.max(1, (side - arcW) / 2);
  return { r, cx: side / 2, cy: side / 2 };
}
function arcPath(cx, cy, r, a0, a1) {
  const rad = (a) => (a * Math.PI) / 180;
  const x0 = cx + r * Math.cos(rad(a0)), y0 = cy + r * Math.sin(rad(a0));
  const x1 = cx + r * Math.cos(rad(a1)), y1 = cy + r * Math.sin(rad(a1));
  const large = a1 - a0 > 180 ? 1 : 0;
  return 'M' + x0.toFixed(2) + ' ' + y0.toFixed(2) + 'A' + r.toFixed(2) + ' ' + r.toFixed(2) + ' 0 ' + large + ' 1 ' + x1.toFixed(2) + ' ' + y1.toFixed(2);
}

function gaugeHTML(w, tok) {
  const W = w.w, H = w.h, side = Math.min(W, H);
  const st = ensureStyle(w);
  const accent = st.accent || tok.accent;
  const color = st.color || tok.text;
  const semi = st.variant === 'arc';
  let aw = st.size === 'lg' ? 10 : st.size === 'sm' ? 5 : 7;
  if (side < 72 && aw > 5) aw = 5;
  const { r, cx, cy } = arcPoints(side, aw);
  const a0 = semi ? 180 : 135;
  const sweep = semi ? 180 : 270;
  const ratio = ratioOf(w);
  const bg = arcPath(cx, cy, r, a0, a0 + sweep);
  let fg = '';
  if (ratio > 0.002) fg = '<path d="' + arcPath(cx, cy, r, a0, a0 + sweep * ratio) + '" fill="none" stroke="' + accent + '" stroke-width="' + aw + '" stroke-linecap="round"/>';
  const svg = '<svg width="' + side + '" height="' + side + '" viewBox="0 0 ' + side + ' ' + side + '" style="display:block;overflow:visible">' +
    '<path d="' + bg + '" fill="none" stroke="' + tok.muted + '" stroke-opacity="' + (70 / 255).toFixed(3) + '" stroke-width="' + aw + '" stroke-linecap="round"/>' + fg + '</svg>';
  const vf = side >= 92 ? 24 : 16;
  const vw = side - 2 * aw - 6;
  const vcy = H / 2 + (semi ? -side / 10 : -5);
  const vtop = vcy - (vf * 1.25) / 2;
  let h = '<div style="position:absolute;left:' + ((W - side) / 2) + 'px;top:' + ((H - side) / 2) + 'px;width:' + side + 'px;height:' + side + 'px">' + svg + '</div>';
  h += '<div style="position:absolute;left:' + ((W - vw) / 2) + 'px;top:' + vtop.toFixed(1) + 'px;width:' + vw + 'px;text-align:center;font-size:' + vf + 'px;line-height:' + (vf * 1.25) + 'px;color:' + color + ';white-space:nowrap;overflow:hidden;font-variant-numeric:tabular-nums">' + esc(formatValue(w)) + '</div>';
  if (w.label) {
    const lw = side - aw;
    const lcy = H / 2 + (semi ? side / 4 : (side >= 80 ? 14 : 12));
    h += '<div style="position:absolute;left:' + ((W - lw) / 2) + 'px;top:' + (lcy - 8).toFixed(1) + 'px;width:' + lw + 'px;text-align:center;font-size:12px;line-height:16px;color:' + tok.muted + ';white-space:nowrap;overflow:hidden;text-overflow:ellipsis">' + esc(w.label) + '</div>';
  }
  return h;
}

function barHTML(w, tok) {
  const W = w.w, H = w.h, pad = 6;
  const st = ensureStyle(w);
  const accent = st.accent || tok.accent;
  const color = st.color || tok.text;
  const vf = st.size === 'lg' ? 24 : st.size === 'sm' ? 12 : 16;
  const rowH = st.size === 'lg' ? 28 : 18;
  const lh = vf * 1.25;
  let h = '';
  if (w.label && W >= 104) {
    h += '<div style="position:absolute;left:' + pad + 'px;top:' + (pad + (rowH - 16) / 2 - 1) + 'px;width:' + Math.max(0, W - 2 * pad - 76) + 'px;font-size:12px;line-height:16px;color:' + tok.muted + ';text-align:left;white-space:nowrap;overflow:hidden">' + esc(w.label) + '</div>';
  }
  const vw = 72;
  h += '<div style="position:absolute;left:' + (W - pad - vw) + 'px;top:' + (pad + (rowH - lh) / 2 - 1).toFixed(1) + 'px;width:' + vw + 'px;font-size:' + vf + 'px;line-height:' + lh + 'px;color:' + color + ';text-align:right;white-space:nowrap;overflow:hidden;font-variant-numeric:tabular-nums">' + esc(formatValue(w)) + '</div>';
  let barH = H - 2 * pad - rowH;
  barH = clamp(barH, 4, 12);
  const bw = Math.max(0, W - 2 * pad);
  const radius = st.variant === 'solid' ? 2 : st.variant === 'seg' ? 1 : Math.floor(barH / 2);
  const ratio = ratioOf(w);
  const fillW = Math.round(bw * ratio);
  h += '<div style="position:absolute;left:' + pad + 'px;top:' + (H - pad - barH) + 'px;width:' + bw + 'px;height:' + barH + 'px;border-radius:' + radius + 'px;background:' + rgba(hexToRgb(tok.muted), 60 / 255) + ';overflow:hidden">';
  if (fillW > 0) h += '<div style="width:' + fillW + 'px;height:100%;border-radius:' + radius + 'px;background:' + accent + '"></div>';
  h += '</div>';
  return h;
}

function statHTML(w, tok) {
  const W = w.w, H = w.h, pad = 4;
  const st = ensureStyle(w);
  const color = st.color || tok.text;
  const align = st.align || 'left';
  const cands = st.size === 'lg' ? [[40, 46], [24, 30], [16, 20]] : st.size === 'sm' ? [[16, 20], [12, 14]] : [[24, 30], [16, 20], [12, 14]];
  const hasLabel = !!w.label;
  const labelH = hasLabel ? 14 : 0;
  const avail = H - 2 * pad - labelH;
  let pick = cands.length - 1;
  for (let i = 0; i < cands.length; i++) { if (cands[i][1] <= avail) { pick = i; break; } }
  const [vf, vh] = cands[pick];
  let h = '';
  if (hasLabel) {
    h += '<div style="position:absolute;left:' + pad + 'px;top:' + (pad - 1) + 'px;width:' + Math.max(0, W - 2 * pad) + 'px;font-size:12px;line-height:16px;color:' + tok.muted + ';text-align:' + align + ';white-space:nowrap;overflow:hidden">' + esc(w.label) + '</div>';
  }
  let y = hasLabel ? (H - pad - vh) : Math.floor((H - vh) / 2);
  y = Math.max(y, pad + labelH - 2);
  h += '<div style="position:absolute;left:' + pad + 'px;top:' + y + 'px;width:' + Math.max(0, W - 2 * pad) + 'px;height:' + vh + 'px;font-size:' + vf + 'px;line-height:' + vh + 'px;color:' + color + ';text-align:' + align + ';white-space:nowrap;overflow:hidden;font-variant-numeric:tabular-nums">' + esc(formatValue(w)) + '</div>';
  return h;
}

function textHTML(w, tok) {
  const st = ensureStyle(w);
  const f = st.size === 'lg' ? 24 : st.size === 'sm' ? 12 : 16;
  const txt = w.metric ? formatValue(w) : (w.text || '');
  return '<div style="position:absolute;left:4px;top:4px;width:' + Math.max(0, w.w - 8) + 'px;max-height:' + Math.max(0, w.h - 8) + 'px;font-size:' + f + 'px;line-height:' + (f * 1.34).toFixed(1) + 'px;color:' + (st.color || tok.text) + ';text-align:' + (st.align || 'left') + ';white-space:pre-wrap;word-break:break-word;overflow:hidden">' + esc(txt) + '</div>';
}

function sparkHTML(w, tok) {
  const W = w.w, H = w.h, pad = 6;
  const st = ensureStyle(w);
  const accent = st.accent || tok.accent;
  const color = st.color || tok.text;
  const title = !!w.label && H >= 46;
  let top = pad, h = '';
  if (title) {
    h += '<div style="position:absolute;left:' + pad + 'px;top:' + (pad - 2) + 'px;width:' + Math.max(0, W - 2 * pad - 58) + 'px;font-size:12px;line-height:16px;color:' + tok.muted + ';text-align:left;white-space:nowrap;overflow:hidden">' + esc(w.label) + '</div>';
    h += '<div style="position:absolute;left:' + (W - pad - 80) + 'px;top:' + (pad - 2) + 'px;width:80px;font-size:12px;line-height:16px;color:' + color + ';text-align:right;white-space:nowrap;overflow:hidden">' + esc(formatValue(w)) + '</div>';
    top = pad + 15;
  }
  let chh = H - top - pad;
  if (chh < 16) { top = 2; chh = H - 4; }
  const cw = Math.max(0, W - 2 * pad);
  const key = (page() ? page().id || ('p' + S.pageIdx) : 'p') + '/' + w.id;
  let hist = S.spark[key];
  if (!hist) { hist = new Array(32).fill(0); S.spark[key] = hist; }
  const n = hist.length;
  let d = '';
  let any = false;
  for (let i = 0; i < n; i++) {
    if (hist[i] > 0) any = true;
    const x = cw > 0 ? (i / (n - 1)) * cw : 0;
    const v = clamp(hist[i] / 1000, 0, 1);
    const y = chh - 1 - v * Math.max(1, chh - 2);
    d += (i === 0 ? 'M' : 'L') + x.toFixed(1) + ' ' + y.toFixed(1);
  }
  const svg = '<svg width="' + cw + '" height="' + chh + '" viewBox="0 0 ' + cw + ' ' + chh + '" style="display:block;overflow:hidden"><path d="' + d + '" fill="none" stroke="' + (any ? accent : rgba(hexToRgb(tok.muted), 0.5)) + '" stroke-width="2" stroke-linejoin="round" stroke-linecap="round"/></svg>';
  h += '<div style="position:absolute;left:' + pad + 'px;top:' + top + 'px;width:' + cw + 'px;height:' + chh + 'px;overflow:hidden">' + svg + '</div>';
  return h;
}

function clockHTML(w, tok) {
  const W = w.w, H = w.h, pad = 4;
  const st = ensureStyle(w);
  const vf = st.size === 'lg' ? (H >= 56 ? 40 : 24) : st.size === 'sm' ? 16 : 24;
  const lh = Math.round(vf * 1.25);
  const val = w.metric ? formatValue(w) : '--:--';
  let h = '<div style="position:absolute;left:' + pad + 'px;top:' + pad + 'px;width:' + Math.max(0, W - 2 * pad) + 'px;font-size:' + vf + 'px;line-height:' + lh + 'px;color:' + (st.color || tok.text) + ';text-align:center;white-space:nowrap;overflow:hidden;font-variant-numeric:tabular-nums">' + esc(val) + '</div>';
  let sub = w.label || '';
  const dm = metricOf('clock.date');
  if (dm && dm.isStr) sub = dm.str;
  if (sub) {
    h += '<div style="position:absolute;left:' + pad + 'px;bottom:' + pad + 'px;width:' + Math.max(0, W - 2 * pad) + 'px;font-size:12px;line-height:16px;color:' + tok.muted + ';text-align:center;white-space:nowrap;overflow:hidden">' + esc(sub) + '</div>';
  }
  return h;
}

function stickerHTML(w, tok) {
  const a = w.asset ? S.assets[w.asset] : null;
  if (a) {
    const src = '/api/assets/' + encodeURIComponent(a.id) + '?v=' + encodeURIComponent(a.crc || a.updatedAt || '');
    return '<img src="' + src + '" alt="" draggable="false" style="position:absolute;left:0;top:0;width:100%;height:100%;object-fit:fill;display:block">';
  }
  return '<div style="position:absolute;left:4px;top:50%;transform:translateY(-50%);width:' + Math.max(0, w.w - 8) + 'px;text-align:center;font-size:12px;color:' + tok.muted + '">贴图缺失</div>';
}

function widgetInnerHTML(w, tok) {
  switch (w.type) {
    case 'gauge': return gaugeHTML(w, tok);
    case 'bar': return barHTML(w, tok);
    case 'stat': return statHTML(w, tok);
    case 'text': return textHTML(w, tok);
    case 'spark': return sparkHTML(w, tok);
    case 'clock': return clockHTML(w, tok);
    case 'sticker': return stickerHTML(w, tok);
    default: return '';
  }
}

function widgetBoxStyle(w, tok) {
  const st = ensureStyle(w);
  let s = 'left:' + w.x + 'px;top:' + w.y + 'px;width:' + w.w + 'px;height:' + w.h + 'px;z-index:' + (10 + (w.z | 0)) + ';';
  if (w.rot) s += 'transform:rotate(' + w.rot + 'deg);';
  if (w.opacity != null && w.opacity < 100) s += 'opacity:' + clamp(w.opacity, 0, 100) / 100 + ';';
  if (st.bg === 'card') {
    const r = Math.min(tok.radius, Math.floor(Math.min(w.w, w.h) / 2));
    const ba = (st.bgAlpha == null || st.bgAlpha === '') ? tok.cardAlpha : clamp(Number(st.bgAlpha), 0, 100);
    s += 'background:' + rgba(hexToRgb(tok.card), ba / 100) + ';border-radius:' + r + 'px;';
    if (tok.border) s += 'border:1px solid ' + mix(tok.accent, tok.card, 215) + ';';
  }
  return s;
}

function widgetHTML(w, tok, interactive, selected) {
  const inner = widgetInnerHTML(w, tok);
  const cls = 'w' + (interactive && selected ? ' sel' : '');
  return '<div class="' + cls + '" data-id="' + esc(w.id) + '" style="' + widgetBoxStyle(w, tok) + '">' + inner + '</div>';
}

function sortWidgets(list) {
  return list.map((w, i) => ({ w, i })).sort((a, b) => ((a.w.z | 0) - (b.w.z | 0)) || (a.i - b.i)).map((x) => x.w);
}

function renderStage() {
  const stage = $('#stage');
  if (!stage || !S.cfg) return;
  const tok = S.tokens || resolveTokens();
  const pg = page();
  if (!pg) { stage.innerHTML = ''; return; }
  const SW = screenW(), SH = screenH();
  syncZoomBox();
  renderOrientBtn();
  const chin = $('#chinSize');
  if (chin) chin.textContent = SW + ' × ' + SH;
  let h = '<div class="screenClip" style="background:' + tok.bg + '">';
  h += '<div class="safearea" style="width:' + (SW - 2 * PAD) + 'px;height:' + (SH - 2 * PAD) + 'px" aria-hidden="true"></div>';
  h += chromeHTML(S.cfg, S.pageIdx, tok);
  const ws = sortWidgets(pg.widgets);
  for (const w of ws) h += widgetHTML(w, tok, true, w.id === S.sel);
  h += guidesHTML();
  h += '</div>';
  const sw = selWidget();
  if (sw) h += handlesHTML(sw, tok);
  stage.innerHTML = h;
}

function guidesHTML() {
  if (!S.guides || !S.guides.length) return '';
  return S.guides.map((g) => g.axis === 'v'
    ? '<div class="guide" style="left:' + g.pos + 'px;top:0;width:1px;height:' + screenH() + 'px"></div>'
    : '<div class="guide" style="top:' + g.pos + 'px;left:0;height:1px;width:' + screenW() + 'px"></div>').join('');
}

function handlesHTML(w, tok) {
  // Overlay in the widget's local (rotated) frame so handles stay attached while rotating.
  const hs = 10;
  const hh = 12;
  return '<div style="position:absolute;left:' + w.x + 'px;top:' + w.y + 'px;width:' + w.w + 'px;height:' + w.h + 'px;z-index:9999;pointer-events:none;' + (w.rot ? 'transform:rotate(' + w.rot + 'deg);' : '') + 'transform-origin:50% 50%">' +
    '<div class="rotline" style="left:50%;top:' + (-20) + 'px;height:20px"></div>' +
    '<div class="handle rot" data-handle="rot" style="left:' + (w.w / 2 - hh / 2) + 'px;top:' + (-20 - hh) + 'px"></div>' +
    ['nw', 'ne', 'sw', 'se'].map((k) => {
      const x = k.includes('w') ? -hs / 2 : w.w - hs / 2;
      const y = k.includes('n') ? -hs / 2 : w.h - hs / 2;
      return '<div class="handle ' + k + '" data-handle="' + k + '" style="left:' + x + 'px;top:' + y + 'px"></div>';
    }).join('') + '</div>';
}

/* ------------------------------------------------------------------ zoom */

function syncZoomBox() {
  const outer = $('#screenOuter'), stage = $('#stage');
  if (!outer || !stage) return;
  const SW = screenW(), SH = screenH();
  outer.style.width = SW * S.zoom + 'px';
  outer.style.height = SH * S.zoom + 'px';
  stage.style.width = SW + 'px';
  stage.style.height = SH + 'px';
  stage.style.transform = 'scale(' + S.zoom + ')';
}

function setZoom(z, auto = false) {
  S.zoom = clamp(Math.round(z * 20) / 20, 0.7, 3);
  S.zoomAuto = auto;
  syncZoomBox();
  const zl = $('#zoomLabel');
  if (zl) zl.textContent = S.zoom.toFixed(2).replace(/0$/, '').replace(/\.$/, '') + '×';
}

function fitZoom() {
  const wrap = $('.deviceWrap');
  if (!wrap) return;
  let availH = wrap.clientHeight - 24;
  // On narrow layouts the device area has no fixed height; fall back to a sensible cap.
  if (availH < 200) availH = 400;
  const availW = Math.max(200, wrap.clientWidth - 60);
  // device frame + chin + paddings take ~ 64px horizontally and ~ 78px vertically
  const SW = screenW(), SH = screenH();
  let z = Math.min((availW - 64) / SW, (availH - 54) / SH);
  z = clamp(z, 0.7, 2.6);
  setZoom(z, true);
}

/* ------------------------------------------------------------------ rendering UI */

const PALETTE = [
  ['gauge', '◴'], ['bar', '▬'], ['stat', '#'], ['text', '文'], ['spark', '∿'], ['clock', '◷'], ['sticker', '▣'],
];

function renderTop() {
  const dev = (S.live && S.live.device) || (S.state && S.state.device) || {};
  const pill = $('#devPill'), txt = $('#devPillText');
  const busy = (S.live && S.live.busy) || '';
  if (dev.connected) {
    const src = dev.source === 'ble' ? '蓝牙' : 'USB';
    let label = src + ' 已连接';
    const bat = S.deviceStatus && typeof S.deviceStatus.battery === 'number' ? S.deviceStatus.battery : null;
    if (bat != null) label += ' · ' + bat + '%';
    pill.className = 'pill ' + (busy ? 'busy' : 'online');
    txt.textContent = busy ? ('处理中… ' + busy) : label;
  } else {
    pill.className = 'pill offline';
    txt.textContent = '未连接';
  }
  // apply button state
  const meta = (S.state && S.state.draftMeta) || {};
  const ready = !meta.errors || !meta.errors.length;
  const differs = meta.hash && meta.hash !== (S.state && S.state.appliedHash);
  const btn = $('#btnApply');
  btn.disabled = S.busyBtn;
  btn.classList.toggle('pulse', !!(differs && dev.connected && ready));
  $('#btnRead').disabled = !dev.connected || S.busyBtn;
}

function updateHashLine() {
  const meta = (S.state && S.state.draftMeta) || {};
  const el = $('#hashLine'), met = $('#metaLine');
  if (!el) return;
  el.classList.remove('match', 'diff', 'err');
  if (meta.errors && meta.errors.length) {
    el.classList.add('err');
    el.textContent = '草稿未通过校验';
    met.textContent = meta.errors[0];
    return;
  }
  const hash = meta.hash || '';
  const applied = (S.state && S.state.appliedHash) || '';
  if (hash && hash === applied) {
    el.classList.add('match');
    el.textContent = '已应用 ' + applied;
    met.textContent = (S.dirty ? '正在保存… · ' : '') + (meta.bytes || 0) + ' / ' + LIM.MAX_CONFIG_BYTES + ' 字节 · 与副屏一致';
  } else {
    el.classList.add('diff');
    el.textContent = '草稿 ' + (hash || '—');
    met.textContent = (S.dirty ? '正在保存… · ' : '') + (meta.bytes || 0) + ' / ' + LIM.MAX_CONFIG_BYTES + ' 字节 · 尚未应用到副屏';
  }
  // byte budget warning
  if ((meta.bytes || 0) > LIM.MAX_CONFIG_BYTES) {
    el.classList.add('err');
    met.textContent = '配置体积超过 ' + LIM.MAX_CONFIG_BYTES + ' 字节上限，请精简文字或减少组件';
  }
}

function renderPalette() {
  const el = $('#palette');
  if (el.dataset.ready) return;
  el.innerHTML = PALETTE.map(([t, ico]) => '<button class="pal-btn" data-add="' + t + '" title="' + esc(TYPES.find((x) => x.t === t).hint) + '"><span class="ico">' + ico + '</span>' + TYPE_NAME[t] + '</button>').join('');
  el.dataset.ready = '1';
  el.addEventListener('click', (e) => {
    const b = e.target.closest('[data-add]');
    if (b) addWidget(b.dataset.add);
  });
}

function renderPages() {
  const el = $('#pageTabs');
  if (!S.cfg) return;
  let h = S.cfg.pages.map((p, i) => {
    const name = p.title || ('第 ' + (i + 1) + ' 页');
    const act = i === S.pageIdx;
    return '<span class="tabwrap' + (act ? ' active' : '') + '">' +
      '<button class="pagetab' + (act ? ' active' : '') + '" data-page="' + i + '" title="' + esc(name) + '（双击重命名）">' + esc(name) + '</button>' +
      '<button class="tabdel" data-delpage="' + i + '" title="删除页面" aria-label="删除页面 ' + esc(name) + '">×</button>' +
      '</span>';
  }).join('');
  h += '<button class="tabadd" id="btnAddPageTop" title="新增页面"' + (S.cfg.pages.length >= LIM.MAX_PAGES ? ' disabled' : '') + ' aria-label="新增页面">+</button>';
  el.innerHTML = h;
}

function addPage() {
  if (!S.cfg) return;
  const pages = S.cfg.pages;
  if (pages.length >= LIM.MAX_PAGES) { toast('最多 ' + LIM.MAX_PAGES + ' 页', true); return; }
  let n = pages.length + 1;
  const ids = new Set(pages.map((p) => p.id));
  while (ids.has('p' + n)) n++;
  pages.push({ id: 'p' + n, title: '页面 ' + (pages.length + 1), widgets: [] });
  S.pageIdx = pages.length - 1;
  S.sel = null;
  changed();
  renderPagesTab();
}

function deletePage(idx) {
  if (!S.cfg) return;
  const pages = S.cfg.pages;
  if (idx < 0 || idx >= pages.length) return;
  if (pages.length <= 1) { toast('至少保留 1 页', true); return; }
  pages.splice(idx, 1);
  if (idx < S.pageIdx) S.pageIdx--;
  S.pageIdx = clamp(S.pageIdx, 0, pages.length - 1);
  S.sel = null;
  changed();
  renderPagesTab();
}

function renderLayers() {
  const pg = page();
  const el = $('#layers');
  if (!pg) { el.innerHTML = ''; return; }
  const ws = sortWidgets(pg.widgets).reverse();
  if (!ws.length) {
    el.innerHTML = '<div class="empty">这一页还没有组件<br>从上方「添加组件」开始</div>';
  } else {
    el.innerHTML = ws.map((w) => {
      const name = w.type === 'text' ? (w.text || '文本').split('\n')[0] : (w.label || w.metric || TYPE_NAME[w.type]);
      return '<li class="layer' + (w.id === S.sel ? ' sel' : '') + '" data-id="' + esc(w.id) + '">' +
        '<span class="ico">' + TYPE_ICO[w.type] + '</span>' +
        '<span class="nm">' + esc(name || TYPE_NAME[w.type]) + '<br><span class="tag">' + TYPE_NAME[w.type] + ' · ' + w.w + '×' + w.h + '</span></span>' +
        '<span class="acts">' +
        '<button class="iconbtn" data-act="up" title="上移一层（提高层级）">▲</button>' +
        '<button class="iconbtn" data-act="down" title="下移一层（降低层级）">▼</button>' +
        '<button class="iconbtn" data-act="dup" title="复制">⧉</button>' +
        '<button class="iconbtn" data-act="del" title="删除">✕</button>' +
        '</span></li>';
    }).join('');
  }
  const total = S.cfg.pages.reduce((n, p) => n + p.widgets.length, 0);
  $('#widgetCount').textContent = ws.length + '/' + LIM.MAX_WIDGETS_PAGE + ' · 共 ' + total + '/' + LIM.MAX_WIDGETS_TOTAL;
}

/* ---- properties panel ---- */

function metricOptions(cur) {
  const cat = (S.state && S.state.catalog) || [];
  const groups = {};
  cat.forEach((m) => { (groups[m.group || '指标'] = groups[m.group || '指标'] || []).push(m); });
  let h = '<option value="">（不绑定指标）</option>';
  let found = false;
  for (const g of Object.keys(groups)) {
    h += '<optgroup label="' + esc(g) + '">';
    for (const m of groups[g]) {
      if (m.key === cur) found = true;
      h += '<option value="' + esc(m.key) + '"' + (m.key === cur ? ' selected' : '') + '>' + esc(m.label) + '（' + esc(m.key) + '）</option>';
    }
    h += '</optgroup>';
  }
  if (cur && !found) h += '<optgroup label="当前"><option value="' + esc(cur) + '" selected>' + esc(cur) + '</option></optgroup>';
  h += '<option value="__custom">自定义指标键…</option>';
  return h;
}

function seg(dataK, cur, opts) {
  return '<div class="seg" data-seg="' + dataK + '">' + opts.map(([v, n]) =>
    '<button type="button" class="' + (String(cur) === String(v) ? 'on' : '') + '" data-v="' + esc(v) + '">' + esc(n) + '</button>').join('') + '</div>';
}

function renderProps() {
  const el = $('#props');
  if (!S.cfg) { el.innerHTML = ''; return; }
  const w = selWidget();
  if (!w) {
    el.innerHTML = '<div class="ph"><h3>组件属性</h3></div>' +
      '<div class="props-empty">在画布或图层列表中选择一个组件<br>即可编辑它的数据、样式和位置</div>' +
      '<p class="tip">当前页面：<b>' + esc(page().title || '') + '</b>，共 ' + page().widgets.length + ' 个组件。</p>' +
      '<p class="tip">可拖拽画布上的组件自由摆放；右侧属性可精确输入坐标、尺寸、旋转角度与透明度。</p>';
    return;
  }
  const st = ensureStyle(w);
  const isSticker = w.type === 'sticker';
  const hasRange = ['gauge', 'bar', 'spark'].includes(w.type);
  const hasAccent = ['gauge', 'bar', 'spark'].includes(w.type);
  const variantOpts = w.type === 'gauge' ? [['ring', '环形'], ['arc', '半圆']] : w.type === 'bar' ? [['smooth', '圆角'], ['seg', '细角'], ['solid', '直角']] : w.type === 'spark' ? [['line', '折线'], ['area', '面积']] : [];
  const assets = Object.values(S.assets);
  const live = formatValue(w);
  let h = '<div class="ph"><h3>' + TYPE_NAME[w.type] + ' · ' + esc(w.id) + '</h3><span class="sub">实时预览值：' + esc(live) + '</span></div>';

  h += '<div class="pgroup"><div class="ptitle">数据</div>';
  if (w.type === 'clock') {
    h += '<div class="field"><label>时间指标</label><select class="input" data-k="metric">' + metricOptions(w.metric || '') + '</select></div>';
    h += '<div class="field"><label>副标题（未绑定 clock.date 时显示）</label><input class="input" data-k="label" maxlength="24" value="' + esc(w.label || '') + '"></div>';
  } else if (w.type === 'text') {
    h += '<div class="field"><label>文本内容（最多 96 字节，支持换行）</label><textarea class="input" data-k="text" maxlength="96" rows="3">' + esc(w.text || '') + '</textarea></div>';
    h += '<div class="field"><label>绑定指标（可选，设置后显示实时值而不是文本）</label><select class="input" data-k="metric">' + metricOptions(w.metric || '') + '</select></div>';
  } else if (isSticker) {
    h += '<div class="field"><label>贴图</label><select class="input" data-k="asset"><option value="">（未选择）</option>' +
      assets.map((a) => '<option value="' + esc(a.id) + '"' + (a.id === w.asset ? ' selected' : '') + '>' + esc(a.id) + '（' + a.w + '×' + a.h + '）</option>').join('') +
      (w.asset && !S.assets[w.asset] ? '<option value="' + esc(w.asset) + '" selected>' + esc(w.asset) + '（素材缺失）</option>' : '') +
      '</select></div>';
    if (!assets.length) h += '<p class="tip">还没有贴图，请到「贴图」页上传图片。</p>';
  } else {
    h += '<div class="field"><label>指标</label><select class="input" data-k="metric">' + metricOptions(w.metric || '') + '</select></div>';
    h += '<div class="pgrid">' +
      '<div class="field"><label>标题 / 标签</label><input class="input" data-k="label" maxlength="24" value="' + esc(w.label || '') + '"></div>' +
      '<div class="field"><label>单位</label><input class="input" data-k="unit" maxlength="7" value="' + esc(w.unit || '') + '" placeholder="如 % / GB"></div>' +
      (w.type === 'stat' ? '' : '') + '</div>';
    if (hasRange) {
      h += '<div class="pgrid"><div class="field"><label>最小值</label><input class="input" type="number" data-k="min" step="any" value="' + (w.min == null ? '' : w.min) + '" placeholder="0"></div>' +
        '<div class="field"><label>最大值</label><input class="input" type="number" data-k="max" step="any" value="' + (w.max == null ? '' : w.max) + '" placeholder="100"></div></div>';
    }
    if (w.type === 'text') {
      h += '<div class="field"><label>文本</label><textarea class="input" data-k="text" maxlength="96" rows="2">' + esc(w.text || '') + '</textarea></div>';
    }
  }
  h += '</div>';

  h += '<div class="pgroup"><div class="ptitle">样式</div>';
  if (hasAccent) {
    h += '<div class="pgrid">' +
      '<div class="field"><label>' + (w.type === 'gauge' ? '环颜色' : w.type === 'bar' ? '进度条颜色' : '折线颜色') + '</label><span class="colwrap"><input type="color" data-color="style.accent" value="' + esc(st.accent || (S.tokens && S.tokens.accent) || '#38BDF8') + '"><input class="input mono" data-k="style.accent" maxlength="7" placeholder="跟随主题" value="' + esc(st.accent || '') + '"></span></div>' +
      '</div>';
  }
  if (!isSticker) {
    h += '<div class="pgrid"><div class="field"><label>文字颜色</label><span class="colwrap"><input type="color" data-color="style.color" value="' + esc(st.color || (S.tokens && S.tokens.text) || '#EAF2FF') + '"><input class="input mono" data-k="style.color" maxlength="7" placeholder="跟随主题" value="' + esc(st.color || '') + '"></span></div></div>';
  }
  if (!isSticker) {
    let segs = '<div class="pgrid">';
    segs += '<div class="field"><label>字号</label>' + seg('style.size', st.size || 'md', [['sm', '小'], ['md', '中'], ['lg', '大']]) + '</div>';
    if (variantOpts.length) {
      segs += '<div class="field"><label>样式变体</label>' + seg('style.variant', st.variant, variantOpts) + '</div>';
    }
    segs += '</div>';
    h += segs;
    if (w.type === 'stat' || w.type === 'text' || w.type === 'clock') {
      h += '<div class="field"><label>对齐方式</label>' + seg('style.align', st.align || 'left', [['left', '左对齐'], ['center', '居中'], ['right', '右对齐']]) + '</div>';
    }
  }
  h += '<div class="field"><label>背景</label>' + seg('style.bg', st.bg || 'card', [['card', '卡片底'], ['none', '无背景']]) + '</div>';
  if ((st.bg || 'card') === 'card') {
    const inherit = st.bgAlpha == null || st.bgAlpha === '';
    const eff = inherit ? clamp(Number((S.tokens && S.tokens.cardAlpha) || 0), 0, 100) : clamp(Number(st.bgAlpha) || 0, 0, 100);
    h += '<div class="field"><label id="bgAlphaLabel">背景不透明度' + (inherit ? '（跟随主题 ' + eff + '%）' : '') + '</label>' +
      '<span class="colwrap"><input type="range" min="0" max="100" step="1" data-k="style.bgAlpha" value="' + eff + '">' +
      '<span class="rngval" id="bgAlphaVal">' + eff + '%</span>' +
      '<button class="btn small ghost" id="bgAlphaClear" data-act="clearBgAlpha" title="恢复为跟随主题的卡片不透明度" style="' + (inherit ? 'display:none' : '') + '">跟随主题</button>' +
      '</span></div>';
  }
  h += '</div>';

  h += '<div class="pgroup"><div class="ptitle">位置与变换</div>' +
    '<div class="pgrid three">' +
    '<div class="field"><label>X</label><input class="input" type="number" data-k="x" value="' + w.x + '"></div>' +
    '<div class="field"><label>Y</label><input class="input" type="number" data-k="y" value="' + w.y + '"></div>' +
    '<div class="field"><label>层级 Z</label><input class="input" type="number" data-k="z" value="' + (w.z | 0) + '"></div>' +
    '</div>' +
    '<div class="pgrid three">' +
    '<div class="field"><label>宽</label><input class="input" type="number" data-k="w" min="8" max="' + (screenW() - 2 * PAD) + '" value="' + w.w + '"></div>' +
    '<div class="field"><label>高</label><input class="input" type="number" data-k="h" min="8" max="' + (screenH() - 2 * PAD) + '" value="' + w.h + '"></div>' +
    '<div class="field"><label>旋转°</label><input class="input" type="number" data-k="rot" min="-180" max="180" value="' + w.rot + '"></div>' +
    '</div>' +
    '<div class="field"><label>不透明度</label><span class="colwrap"><input type="range" min="10" max="100" step="1" data-k="opacity" value="' + (w.opacity == null ? 100 : w.opacity) + '"><span class="rngval" id="opacityVal">' + (w.opacity == null ? 100 : w.opacity) + '%</span></span></div>' +
    '<div class="pactions">' +
    '<button class="btn small" data-act="center">水平居中</button>' +
    '<button class="btn small" data-act="centerV">垂直居中</button>' +
    '<button class="btn small" data-act="resetRot">重置旋转</button>' +
    '<button class="btn small" data-act="top">置顶</button>' +
    '<button class="btn small" data-act="dup">复制</button>' +
    '<button class="btn small danger" data-act="del">删除</button>' +
    '</div></div>';
  el.innerHTML = h;
}

/* ---- theme tab ---- */

function renderThemeTab() {
  if (!S.cfg) return;
  const nameEl = $('#cfgName');
  if (document.activeElement !== nameEl) nameEl.value = S.cfg.name || '';
  const themes = (S.state && S.state.themes) || [];
  $('#themeCards').innerHTML = themes.map((th) => {
    const t = th.tokens;
    const active = S.cfg.theme === th.id;
    return '<div class="themeCard' + (active ? ' active' : '') + '" data-theme="' + esc(th.id) + '">' +
      '<div class="prev" style="background:' + t.bg + '"><div class="bar" style="background:' + t.accent + '"></div>' +
      '<div class="pc" style="background:' + rgba(hexToRgb(t.card), t.cardAlpha / 100) + ';border-color:' + mix(t.accent, t.card, 215) + '"></div>' +
      '<div class="pc" style="background:' + rgba(hexToRgb(t.card), t.cardAlpha / 100) + ';border-color:' + mix(t.accent, t.card, 215) + ';height:30px"></div>' +
      '</div>' +
      '<div class="meta"><b>' + esc(th.name) + '</b><span class="sw"><i style="background:' + t.bg + '"></i><i style="background:' + t.card + '"></i><i style="background:' + t.accent + '"></i><i style="background:' + t.text + '"></i></span></div>' +
      '<div class="sub">' + esc(th.id) + ' · 圆角 ' + t.radius + ' · 卡片透明度 ' + t.cardAlpha + '%</div>' +
      '</div>';
  }).join('');

  // token inputs
  const tok = resolveTokens();
  const o = S.cfg.tokens || {};
  [['bg', 'Bg'], ['card', 'Card'], ['text', 'Text'], ['muted', 'Muted'], ['accent', 'Accent']].forEach(([k, K]) => {
    const col = $('#tok' + K), hex = $('#tok' + K + 'Hex');
    col.value = tok[k];
    if (document.activeElement !== hex) hex.value = o[k] || '';
    hex.placeholder = '继承 ' + tok[k];
    hex.style.borderColor = o[k] && !/^#[0-9a-fA-F]{6}$/.test(o[k]) ? 'var(--err)' : '';
  });
  [['radius', 'Radius', 'px'], ['border', 'Border', ''], ['cardAlpha', 'Alpha', '%']].forEach(([k, K]) => {
    const r = $('#tok' + K), v = $('#tok' + K + 'Val');
    r.value = o[k] != null ? o[k] : tok[k];
    v.textContent = o[k] != null ? (o[k] + (K === 'Border' ? '' : (K === 'Radius' ? ' px' : '%'))) : '继承';
    r.style.opacity = o[k] != null ? 1 : 0.55;
  });
  // palette
  const pal = (S.state && S.state.palette) || [];
  const sw = $('#paletteColors');
  if (sw.dataset.for !== pal.join()) {
    sw.dataset.for = pal.join();
    sw.innerHTML = pal.map((c) => '<span class="swatch" data-color="' + c + '" style="background:' + c + '" title="' + c + '"></span>').join('');
  }
  const sel = selWidget();
  $('#palHint').textContent = sel
    ? (['gauge', 'bar', 'spark'].includes(sel.type) ? '点击色块设置选中组件的强调色（' + sel.id + '）' : '点击色块设置选中组件的文字色（' + sel.id + '）')
    : '点击色块：设置选中组件的强调色/文字色；未选中时设置全局强调色';
}

/* ---- pages & scenes tab ---- */

function renderPagesTab() {
  if (!S.cfg) return;
  $('#pageList').innerHTML = S.cfg.pages.map((p, i) => {
    return '<div class="pagerow" data-pidx="' + i + '">' +
      '<span class="pname">' + (i + 1) + '</span>' +
      '<input class="input mono" data-pk="id" value="' + esc(p.id) + '" maxlength="15" title="页面 ID（用于场景规则与设备协议）" style="flex:0 0 96px">' +
      '<input class="input" data-pk="title" value="' + esc(p.title || '') + '" maxlength="24" placeholder="页面标题">' +
      '<span class="pcount">' + p.widgets.length + ' 组件</span>' +
      '<button class="iconbtn" data-pact="up" title="前移">▲</button>' +
      '<button class="iconbtn" data-pact="down" title="后移">▼</button>' +
      '<button class="iconbtn" data-pact="dup" title="复制页面">⧉</button>' +
      '<button class="iconbtn" data-pact="del" title="删除页面">✕</button>' +
      '</div>';
  }).join('');
  const st = S.cfg.settings;
  $('#setRotate').value = st.rotateSec | 0;
  $('#setManualPause').value = st.manualPauseSec | 0;
  $('#setDim').value = st.dimSec | 0;
  $('#setOff').value = st.offSec | 0;
  $('#setWake').checked = !!st.wakeOnData;
  $('#setChrome').checked = !!st.chrome;
  renderRules();
}

const OPS = [['gt', '大于 >'], ['gte', '大于等于 ≥'], ['lt', '小于 <'], ['lte', '小于等于 ≤'], ['eq', '等于 ='], ['ne', '不等于 ≠'], ['contains', '包含文本']];

function renderRules() {
  const el = $('#ruleList');
  const cat = (S.state && S.state.catalog) || [];
  const pages = S.cfg ? S.cfg.pages : [];
  if (!S.rules.length) {
    el.innerHTML = '<div class="empty">还没有场景规则<br>例如：GPU 占用超过 80% 时自动切到「性能监控」页</div>';
    return;
  }
  el.innerHTML = S.rules.map((r, ri) => {
    const conds = (r.conditions || []).map((c, ci) => {
      const isText = c.op === 'contains';
      const isStrMetric = /^(top\.proc|foreground\.app|host\.|clock\.)/.test(c.metric || '');
      const metricSel = '<select class="input cmetric" data-ridx="' + ri + '" data-cidx="' + ci + '" data-ck="metric">' +
        cat.map((m) => '<option value="' + esc(m.key) + '"' + (m.key === c.metric ? ' selected' : '') + '>' + esc(m.label) + '（' + esc(m.key) + '）</option>').join('') +
        (c.metric && !cat.some((m) => m.key === c.metric) ? '<option value="' + esc(c.metric) + '" selected>' + esc(c.metric) + '</option>' : '') +
        '</select>';
      const opSel = '<select class="input cop" data-ridx="' + ri + '" data-cidx="' + ci + '" data-ck="op">' +
        OPS.map(([v, n]) => '<option value="' + v + '"' + (v === c.op ? ' selected' : '') + '>' + n + '</option>').join('') + '</select>';
      const valInput = (isText || isStrMetric)
        ? '<input class="input cval" data-ridx="' + ri + '" data-cidx="' + ci + '" data-ck="text" value="' + esc(c.text || '') + '" placeholder="文本">'
        : '<input class="input cval" type="number" step="any" data-ridx="' + ri + '" data-cidx="' + ci + '" data-ck="value" value="' + (c.value == null ? 0 : c.value) + '">';
      return '<div class="cond">' + metricSel + opSel + valInput +
        '<button class="iconbtn" data-rcondel="' + ri + ':' + ci + '" title="删除条件">✕</button></div>';
    }).join('');
    return '<div class="rule" data-rule="' + ri + '">' +
      '<div class="rhead">' +
      '<label class="chk"><input type="checkbox" data-rk="enabled"' + (r.enabled ? ' checked' : '') + '> 启用</label>' +
      '<input class="input rname" data-rk="name" value="' + esc(r.name || '') + '" maxlength="24" placeholder="规则名称">' +
      '<button class="iconbtn" data-rdel="' + ri + '" title="删除规则">✕</button>' +
      '</div>' +
      '<div class="rmeta">' +
      '<label>匹配方式<div class="seg" data-rseg="' + ri + '">' +
      '<button type="button" class="' + ((r.match || 'all') === 'all' ? 'on' : '') + '" data-v="all">全部满足</button>' +
      '<button type="button" class="' + (r.match === 'any' ? 'on' : '') + '" data-v="any">任一满足</button></div></label>' +
      '<label>切换到页面<select class="input" data-rk="pageId">' + pages.map((p) => '<option value="' + esc(p.id) + '"' + ((r.pageId === p.id || (!r.pageId && pages.indexOf(p) === r.page)) ? ' selected' : '') + '>' + esc(p.title || p.id) + '</option>').join('') + '</select></label>' +
      '<label>保持（秒）<input class="input" type="number" min="0" max="3600" data-rk="holdSec" value="' + (r.holdSec || 10) + '" style="width:84px"></label>' +
      '</div>' +
      conds +
      '<div><button class="btn small" data-raddcond="' + ri + '">+ 添加条件</button></div>' +
      '</div>';
  }).join('');
}

/* ---- stickers tab ---- */

function renderAssets() {
  const assets = Object.values(S.assets).sort((a, b) => (a.id < b.id ? -1 : 1));
  const dev = {};
  ((S.live && S.live.deviceAssets) || (S.state && S.state.deviceAssets) || []).forEach((a) => { dev[a.id] = a; });
  $('#assetCount').textContent = assets.length + ' 个素材';
  const el = $('#assetList');
  if (!assets.length) {
    el.innerHTML = '<div class="empty">素材库为空，上传一张 PNG/JPEG/GIF 图片作为贴图</div>';
  } else {
    el.innerHTML = assets.map((a) => {
      const onDev = !!dev[a.id];
      return '<div class="asset" data-aid="' + esc(a.id) + '">' +
        '<div class="thumb"><img src="/api/assets/' + encodeURIComponent(a.id) + '?v=' + encodeURIComponent(a.crc || a.updatedAt || '') + '" alt="' + esc(a.id) + '"></div>' +
        '<div class="aname"><span>' + esc(a.id) + '</span>' + (onDev ? '<span class="tagok">已在副屏</span>' : '<span class="tagno">仅主机</span>') + '</div>' +
        '<div class="ainfo">' + a.w + '×' + a.h + ' · ' + (a.fmt === 1 ? 'RGB565A8' : 'RGB565') + ' · ' + (a.size / 1024).toFixed(1) + ' KB<br>CRC ' + esc(a.crc || '') + '</div>' +
        '<div class="aacts">' +
        '<button class="btn small" data-aact="push"' + (onDev ? ' title="重新上传到副屏"' : '') + '>推送到副屏</button>' +
        '<button class="btn small ghost" data-aact="use"' + (S.pageIdx >= 0 ? '' : ' disabled') + '>添加到当前页</button>' +
        '<button class="btn small ghost danger" data-aact="del">删除</button>' +
        '</div></div>';
    }).join('');
  }
  const dlist = ((S.live && S.live.deviceAssets) || (S.state && S.state.deviceAssets) || []);
  const dl = $('#deviceAssetList');
  if (!dlist.length) {
    dl.innerHTML = '<div class="empty">' + ((S.live && S.live.device && S.live.device.connected) ? '副屏上还没有贴图' : '设备未连接') + '</div>';
  } else {
    dl.innerHTML = dlist.map((a) => '<div class="asset"><div class="aname"><span>' + esc(a.id) + '</span><span class="tagok">槽位已占用</span></div>' +
      '<div class="ainfo">' + a.w + '×' + a.h + ' · ' + (a.fmt === 1 ? 'RGB565A8' : 'RGB565') + ' · ' + ((a.size || 0) / 1024).toFixed(1) + ' KB<br>CRC ' + esc(a.crc || '—') + '</div></div>').join('');
  }
}

/* ---- device tab ---- */

function kvRow(k, v, cls) {
  return '<span class="k">' + esc(k) + '</span><span class="v ' + (cls || '') + '">' + esc(v == null || v === '' ? '—' : String(v)) + '</span>';
}

function fmtDuration(ms) {
  const s = Math.floor(ms / 1000);
  const d = Math.floor(s / 86400), hh = Math.floor((s % 86400) / 3600), mm = Math.floor((s % 3600) / 60), ss = s % 60;
  if (d > 0) return d + ' 天 ' + hh + ' 小时';
  if (hh > 0) return hh + ' 小时 ' + mm + ' 分';
  if (mm > 0) return mm + ' 分 ' + ss + ' 秒';
  return ss + ' 秒';
}

function renderDeviceTab() {
  const d = (S.live && S.live.device) || (S.state && S.state.device) || {};
  const st = S.deviceStatus || {};
  const rec = (S.state && S.state.deviceRecord) || {};
  $('#storeDir').textContent = '数据目录：' + ((S.state && S.state.storeDir) || '');
  $('#devInfo').innerHTML =
    kvRow('连接状态', d.connected ? '已连接' : '未连接', d.connected ? 'ok' : 'no') +
    kvRow('传输方式', d.connected ? (d.source === 'ble' ? '蓝牙 BLE' : 'USB 串口') : '—') +
    kvRow('链路', d.link || '—') +
    kvRow('固件', st.fw || rec.fw || '—') +
    kvRow('设备名称', st.name || rec.name || '—') +
    kvRow('上次错误', d.lastError || '无') +
    kvRow('收 / 发帧数', (d.rxFrames || 0) + ' / ' + (d.txFrames || 0)) +
    kvRow('连接时间', d.connectedAt ? new Date(d.connectedAt).toLocaleTimeString('zh-CN') : '—');

  $('#devStatus').innerHTML =
    kvRow('电量', typeof st.battery === 'number' ? st.battery + '%' : '—') +
    kvRow('当前页', st.page != null ? ((st.page | 0) + 1) + ' / ' + (st.pages || '?') : '—') +
    kvRow('亮度', st.brightness != null ? st.brightness + '%' : '—') +
    kvRow('屏幕', st.screen === false ? '熄灭' : st.screen === true ? '点亮' : '—') +
    kvRow('空闲内存', st.heap != null ? Math.round(st.heap / 1024) + ' KB' : '—') +
    kvRow('配置 hash', st.hash || '—') +
    kvRow('贴图数量', st.assets != null ? st.assets : '—') +
    kvRow('运行时间', st.uptime != null ? fmtDuration(st.uptime * 1000) : '—') +
    kvRow('蓝牙', st.bleConn ? '已连接电脑' : st.blePairing ? '配对中（等待电脑连接）'
      : st.blePaired ? '已配对 · 等待连接' : st.ble === false ? '未启用' : '未配对') +
    kvRow('蓝牙连接', st.bleConn ? '已连接' : '未连接') +
    kvRow('USB', st.usb ? '已连接' : '未连接') +
    kvRow('活跃规则', (S.live && S.live.activeRule) || '无');

  // metrics table
  const cat = (S.state && S.state.catalog) || [];
  const m = S.metrics || {};
  $('#metricTable').innerHTML = cat.map((c) => {
    let v = m[c.key];
    if (v === undefined) v = '—';
    else if (typeof v === 'number') v = fmtNum(v) + (c.unit && c.unit !== '%' ? ' ' + c.unit : (c.unit || ''));
    return kvRow(c.label, v);
  }).join('');
  $('#liveTs').textContent = S.live && S.live.ts ? '更新于 ' + new Date(S.live.ts).toLocaleTimeString('zh-CN') : '等待数据…';

  // settings form (only fill when not focused)
  if (S.settings) {
    const port = $('#setPort');
    const ports = (S.live && S.live.ports) || (S.state && S.state.ports) || [];
    const cur = S.settings.serialPort || 'auto';
    const opts = [['auto', '自动发现（优先 USB，其次蓝牙）'], ['off', '关闭 USB 串口']].concat(ports.map((p) => [p.name, p.name + ' · ' + (p.product || (p.isUSB ? 'USB' : '串口')) + (p.isPassport ? '  ★ Passport' : '')]));
    if (!opts.some(([v]) => v === cur)) opts.push([cur, cur]);
    const html = opts.map(([v, n]) => '<option value="' + esc(v) + '"' + (v === cur ? ' selected' : '') + '>' + esc(n) + '</option>').join('');
    if (port.dataset.html !== html) { port.innerHTML = html; port.dataset.html = html; }
    $('#setBle').checked = !!S.settings.ble;
    const hz = S.settings.dataHz || 1;
    const sec = Math.min(5, Math.max(0.1, Math.round((1 / hz) * 10) / 10));
    $('#setHz').value = sec;
    $('#setHzVal').textContent = Number(sec).toFixed(1) + ' 秒';
  }

  // page switch buttons (use applied config if present, else draft)
  const applied = (S.state && S.state.applied) || S.cfg;
  const ps = $('#pageSwitch');
  if (applied) {
    const curPage = st.page != null ? (st.page | 0) : -1;
    ps.innerHTML = applied.pages.map((p, i) => '<button class="btn small' + (i === curPage ? ' primary' : '') + '" data-gopage="' + i + '">' + (i + 1) + '. ' + esc(p.title || p.id) + '</button>').join('');
  }
}

/* ------------------------------------------------------------------ full render */

function renderAll() {
  resolveTokens();
  renderTop();
  renderPalette();
  renderPages();
  renderLayers();
  renderProps();
  renderStage();
  updateHashLine();
  renderThemeTab();
  renderPagesTab();
  renderAssets();
  renderDeviceTab();
  const ctl = $('#cfgName');
  if (ctl && S.cfg) ctl.value = S.cfg.name || '';
  if (S.tab === 'design') requestAnimationFrame(() => { if (S.zoomAuto) fitZoom(); });
}

/* ------------------------------------------------------------------ editing */

function changed(opts = {}) {
  if (opts.tokens !== false) resolveTokens();
  renderStage();
  if (opts.layers !== false) renderLayers();
  if (opts.pages !== false) renderPages();
  if (opts.props !== false) renderProps();
  if (opts.theme !== false) renderThemeTab();
  if (opts.device !== false) renderTop();
  updateHashLine();
  if (opts.save !== false) scheduleSave();
}

function scheduleSave() {
  S.dirty = true;
  renderTop();
  updateHashLine();
  clearTimeout(S.saveTimer);
  S.saveTimer = setTimeout(() => { S.saveChain = S.saveChain.then(saveDraft).catch(() => {}); }, 450);
}

async function saveDraft() {
  if (!S.cfg) return;
  const payload = clone(S.cfg);
  try {
    const r = await api('/api/draft', 'PUT', { config: payload });
    if (r.meta) S.state.draftMeta = r.meta;
    S.dirty = false;
    renderTop();
    updateHashLine();
  } catch (e) {
    toast('保存草稿失败：' + e.message, true);
  }
}

function nextWidgetId() {
  const used = new Set();
  S.cfg.pages.forEach((p) => p.widgets.forEach((w) => used.add(w.id)));
  let n = 1;
  while (used.has('w' + n)) n++;
  return 'w' + n;
}

function addWidget(type, extra = {}) {
  const pg = page();
  if (!pg) return;
  if (pg.widgets.length >= LIM.MAX_WIDGETS_PAGE) { toast('每页最多 ' + LIM.MAX_WIDGETS_PAGE + ' 个组件', true); return; }
  const total = S.cfg.pages.reduce((n, p) => n + p.widgets.length, 0);
  if (total >= LIM.MAX_WIDGETS_TOTAL) { toast('全部页面合计最多 ' + LIM.MAX_WIDGETS_TOTAL + ' 个组件', true); return; }
  const maxZ = pg.widgets.reduce((m, w) => Math.max(m, w.z | 0), -1);
  const base = { gauge: [100, 100], bar: [216, 40], stat: [216, 56], text: [200, 40], spark: [216, 78], clock: [140, 52], sticker: [80, 80] }[type] || [120, 60];
  const off = (pg.widgets.length % 6) * 10;
  const w = Object.assign({
    id: nextWidgetId(), type,
    x: 12 + off, y: 36 + off,
    w: base[0], h: base[1], rot: 0, z: Math.min(100, maxZ + 1), opacity: 100,
    style: defaultStyle(type),
  }, extra);
  if (type === 'gauge') Object.assign(w, { metric: 'cpu.pct', label: 'CPU', unit: '%', min: 0, max: 100 });
  if (type === 'bar') Object.assign(w, { metric: 'mem.pct', label: '内存', unit: '%', min: 0, max: 100 });
  if (type === 'stat') Object.assign(w, { metric: 'gpu.pct', label: 'GPU 占用', unit: '%' });
  if (type === 'spark') Object.assign(w, { metric: 'cpu.pct', label: 'CPU 趋势', unit: '%', min: 0, max: 100 });
  if (type === 'clock') Object.assign(w, { metric: 'clock.time', label: '' });
  if (type === 'text') Object.assign(w, { text: '文本内容', style: Object.assign(defaultStyle(type), { size: 'md', color: '', align: 'left', bg: 'none' }) });
  if (type === 'sticker') {
    const first = Object.values(S.assets)[0];
    Object.assign(w, { asset: first ? first.id : '', style: defaultStyle(type) });
  }
  fitWidget(w);
  pg.widgets.push(w);
  S.sel = w.id;
  changed();
  if (type === 'sticker' && !w.asset) toast('已添加贴图组件，请先在「贴图」页上传图片，再在属性里选择贴图');
  else if (type === 'text') { focusProp('text'); }
}

function focusProp(k) {
  requestAnimationFrame(() => {
    const el = $('#props [data-k="' + k + '"]');
    if (el) { el.focus(); if (el.select) el.select(); }
  });
}

function deleteWidget(id) {
  const pg = page();
  if (!pg) return;
  const i = pg.widgets.findIndex((w) => w.id === id);
  if (i < 0) return;
  pg.widgets.splice(i, 1);
  if (S.sel === id) S.sel = null;
  changed();
}

function dupWidget(id) {
  const pg = page();
  const src = pg && pg.widgets.find((w) => w.id === id);
  if (!src) return;
  if (pg.widgets.length >= LIM.MAX_WIDGETS_PAGE) { toast('每页最多 ' + LIM.MAX_WIDGETS_PAGE + ' 个组件', true); return; }
  if (!addWidget(src.type, {})) { /* fallthrough */ }
  // remove the default-added widget and replace with a proper clone
  const added = pg.widgets[pg.widgets.length - 1];
  const c = clone(src);
  c.id = added.id; // keep unique new id
  c.x = src.x + 8;
  c.y = src.y + 8;
  c.z = added.z;
  fitWidget(c);
  pg.widgets[pg.widgets.length - 1] = c;
  S.sel = c.id;
  changed();
}

function swapZ(id, dir) {
  const pg = page();
  if (!pg) return;
  const sorted = sortWidgets(pg.widgets);
  const idx = sorted.findIndex((w) => w.id === id);
  const j = idx + dir;
  if (idx < 0 || j < 0 || j >= sorted.length) return;
  const a = sorted[idx], b = sorted[j];
  const za = a.z | 0, zb = b.z | 0;
  a.z = zb; b.z = za;
  if (a.z === b.z) { a.z = za + dir; b.z = zb - dir; }
  changed({ props: true });
}

function setTop(id) {
  const pg = page();
  if (!pg) return;
  const w = pg.widgets.find((x) => x.id === id);
  if (!w) return;
  const maxZ = pg.widgets.reduce((m, x) => Math.max(m, x.z | 0), 0);
  w.z = Math.min(100, maxZ + 1);
  changed();
}

/* ---- property input handling ---- */

function readColor(v) {
  v = String(v || '').trim();
  if (!v) return '';
  if (/^#?[0-9a-fA-F]{6}$/.test(v)) return '#' + v.replace('#', '').toUpperCase();
  if (/^#?[0-9a-fA-F]{3}$/.test(v)) { const s = v.replace('#', ''); return ('#' + s[0] + s[0] + s[1] + s[1] + s[2] + s[2]).toUpperCase(); }
  return v;
}

function bindProps() {
  const el = $('#props');
  el.addEventListener('input', (e) => {
    const t = e.target;
    const w = selWidget();
    if (!w) return;
    if (t.dataset.color) {
      const key = t.dataset.color;
      const hex = t.value;
      const inp = el.querySelector('[data-k="' + key + '"]');
      if (inp) inp.value = hex;
      setWidgetProp(w, key, hex);
      return;
    }
    const k = t.dataset.k;
    if (!k) return;
    if (k === 'style.accent' || k === 'style.color') {
      const v = readColor(t.value);
      const col = el.querySelector('[data-color="' + k + '"]');
      if (col && /^#[0-9a-fA-F]{6}$/.test(v)) col.value = v;
      setWidgetProp(w, k, v);
      return;
    }
    if (k === 'opacity') {
      const v = clamp(parseInt(t.value, 10) || 0, 10, 100);
      w.opacity = v;
      const ov = $('#opacityVal'); if (ov) ov.textContent = v + '%';
      changed({ props: false, layers: false, theme: false });
      return;
    }
    if (k === 'style.bgAlpha') {
      const v = clamp(parseInt(t.value, 10) || 0, 0, 100);
      ensureStyle(w).bgAlpha = v;
      const ov = $('#bgAlphaVal'); if (ov) ov.textContent = v + '%';
      const lbl = $('#bgAlphaLabel'); if (lbl) lbl.textContent = '背景不透明度';
      const clr = $('#bgAlphaClear'); if (clr) clr.style.display = '';
      changed({ props: false, layers: false, theme: false });
      return;
    }
    if (k === 'x' || k === 'y' || k === 'w' || k === 'h' || k === 'rot' || k === 'z') {
      if (t.value === '' || t.value === '-') return;
      let v = Number(t.value);
      if (!isFinite(v)) return;
      v = Math.round(v);
      if (k === 'rot') v = clamp(((v % 360) + 540) % 360 - 180, -180, 180);
      if (k === 'z') v = clamp(v, -20, 100);
      w[k] = v;
      if (k === 'x' || k === 'y' || k === 'w' || k === 'h') fitWidget(w);
      changed({ props: false, layers: false, theme: false });
      updatePropsGeom(w);
      return;
    }
    if (k === 'min' || k === 'max') {
      if (t.value === '') w[k] = null; else { const v = Number(t.value); if (isFinite(v)) w[k] = v; }
      changed({ props: false, layers: false, theme: false });
      return;
    }
    if (k === 'metric') {
      if (t.value === '__custom') {
        const key = prompt('输入自定义指标键（最多 23 字节，例如 cpu.core0）', w.metric || '');
        if (key && key.trim()) { w.metric = key.trim().slice(0, 23); changed({ props: true }); }
        else renderProps();
        return;
      }
      w.metric = t.value;
      changed({ props: false, layers: true, theme: false });
      return;
    }
    if (k === 'label' || k === 'unit' || k === 'text' || k === 'asset') {
      w[k] = t.value;
      changed({ props: false, layers: k === 'label' || k === 'text', theme: false });
      return;
    }
    if (k.startsWith('style.')) {
      const sk = k.slice(6);
      ensureStyle(w)[sk] = t.value;
      changed({ props: false, layers: false, theme: false });
    }
  });
  el.addEventListener('change', (e) => {
    const t = e.target;
    const w = selWidget();
    if (!w) return;
    if (t.dataset.k === 'style.accent' || t.dataset.k === 'style.color') {
      const v = readColor(t.value);
      if (v && !/^#[0-9a-fA-F]{6}$/.test(v)) { toast('颜色格式应为 #RRGGBB', true); t.value = ensureStyle(w)[t.dataset.k.slice(6)] || ''; return; }
      setWidgetProp(w, t.dataset.k, v);
    }
    const gk = t.dataset.k;
    if (gk === 'x' || gk === 'y' || gk === 'w' || gk === 'h') {
      fitWidget(w);
      updatePropsGeom(w);
      t.value = w[gk];
      changed({ props: false, layers: false, theme: false });
    }
  });
  el.addEventListener('click', (e) => {
    const w = selWidget();
    const segBtn = e.target.closest('.seg button');
    if (segBtn && w) {
      const segEl = segBtn.closest('.seg');
      const key = segEl.dataset.seg;
      const v = segBtn.dataset.v;
      const st = ensureStyle(w);
      st[key.replace('style.', '')] = v;
      $$('button', segEl).forEach((b) => b.classList.toggle('on', b === segBtn));
      changed({ props: false, layers: false, theme: false });
      if (key === 'style.bg') renderProps();
      return;
    }
    const act = e.target.closest('[data-act]');
    if (!act || !w) return;
    const id = w.id;
    switch (act.dataset.act) {
      case 'del': deleteWidget(id); break;
      case 'dup': dupWidget(id); break;
      case 'top': setTop(id); break;
      case 'center': w.x = Math.round((screenW() - w.w) / 2); changed(); break;
      case 'centerV': w.y = Math.round((screenH() - w.h) / 2); changed(); break;
      case 'resetRot': w.rot = 0; changed(); break;
      case 'clearBgAlpha': { delete ensureStyle(w).bgAlpha; changed(); break; }
    }
  });
}

function setWidgetProp(w, key, val) {
  if (key.startsWith('style.')) {
    const sk = key.slice(6);
    ensureStyle(w)[sk] = val;
  } else {
    w[key] = val;
  }
  changed({ props: false, layers: false, theme: false });
}

/* ------------------------------------------------------------------ stage interaction */

function stageZoom() { return S.zoom || 1; }

function bindStage() {
  const stage = $('#stage');
  stage.addEventListener('pointerdown', (e) => {
    if (e.button != null && e.button !== 0) return;
    const handle = e.target.closest('[data-handle]');
    const wEl = e.target.closest('.w[data-id]');
    const pg = page();
    if (!pg) return;
    if (handle) {
      const w = selWidget();
      if (!w) return;
      e.preventDefault();
      S.guides = [];
      S.drag = {
        mode: handle.dataset.handle, sx: e.clientX, sy: e.clientY, w,
        orig: { x: w.x, y: w.y, w: w.w, h: w.h, rot: w.rot },
        pointerId: e.pointerId,
      };
      window.addEventListener('pointermove', onDragMove);
      window.addEventListener('pointerup', onDragEnd, { once: true });
      window.addEventListener('pointercancel', onDragEnd, { once: true });
      return;
    }
    if (wEl) {
      const id = wEl.dataset.id;
      if (S.sel !== id) { S.sel = id; renderStage(); renderLayers(); renderProps(); renderThemeTab(); }
      const w = selWidget();
      if (!w) return;
      e.preventDefault();
      stage.focus({ preventScroll: true });
      S.guides = [];
      S.drag = {
        mode: 'move', sx: e.clientX, sy: e.clientY, w,
        orig: { x: w.x, y: w.y, w: w.w, h: w.h, rot: w.rot },
        moved: false, pointerId: e.pointerId,
      };
      window.addEventListener('pointermove', onDragMove);
      window.addEventListener('pointerup', onDragEnd, { once: true });
      window.addEventListener('pointercancel', onDragEnd, { once: true });
    } else {
      if (S.sel) { S.sel = null; renderStage(); renderLayers(); renderProps(); renderThemeTab(); }
    }
  });

  stage.addEventListener('keydown', (e) => {
    const w = selWidget();
    if (!w) return;
    const step = e.shiftKey ? 10 : 1;
    let used = true;
    switch (e.key) {
      case 'ArrowLeft': w.x -= step; break;
      case 'ArrowRight': w.x += step; break;
      case 'ArrowUp': w.y -= step; break;
      case 'ArrowDown': w.y += step; break;
      case 'Delete': case 'Backspace': deleteWidget(w.id); used = true; e.preventDefault(); return;
      case 'Escape': S.sel = null; renderStage(); renderLayers(); renderProps(); renderThemeTab(); return;
      default:
        if ((e.ctrlKey || e.metaKey) && (e.key === 'd' || e.key === 'D')) { e.preventDefault(); dupWidget(w.id); return; }
        if (e.key === '[' || e.key === ']') {
          const d = e.key === ']' ? 15 : -15;
          w.rot = clamp(((w.rot + d + 540) % 360) - 180, -180, 180);
          break;
        }
        used = false;
    }
    if (used) { e.preventDefault(); fitWidget(w); changed({ props: true }); }
  });
}

function onDragMove(e) {
  const d = S.drag;
  if (!d) return;
  const w = d.w, o = d.orig;
  const z = stageZoom();
  const dx = (e.clientX - d.sx) / z;
  const dy = (e.clientY - d.sy) / z;
  const allowSnap = S.snap && !e.altKey;
  if (d.mode === 'move') {
    if (!d.moved && Math.abs(dx) + Math.abs(dy) < 1) return;
    d.moved = true;
    // x/y are the axis-aligned box in canvas coordinates, so the widget always follows
    // the pointer in screen directions — regardless of its own rot or screen orient.
    let nx = clamp(Math.round(o.x + dx), PAD, screenW() - PAD - w.w);
    let ny = clamp(Math.round(o.y + dy), PAD, screenH() - PAD - w.h);
    if (allowSnap && !o.rot) {
      const sn = snapMove(w, nx, ny);
      nx = sn.x; ny = sn.y;
    }
    w.x = nx;
    w.y = ny;
    S.guides = (allowSnap && !o.rot) ? computeGuides(w) : [];
    renderStage();
    updatePropsGeom(w);
  } else if (d.mode === 'rot') {
    // rotate around widget center in screen coordinates
    const stage = $('#stage');
    const rect = stage.getBoundingClientRect();
    const cx = rect.left + (o.x + o.w / 2) * z;
    const cy = rect.top + (o.y + o.h / 2) * z;
    let ang = Math.atan2(e.clientY - cy, e.clientX - cx) * 180 / Math.PI + 90;
    ang = ((ang % 360) + 360) % 360;
    if (ang > 180) ang -= 360;
    if (e.shiftKey) ang = Math.round(ang / 15) * 15;
    w.rot = clamp(Math.round(ang), -180, 180);
    renderStage();
    updatePropsGeom(w);
  } else {
    // corner resize in widget local frame (handles rotate with the widget), clamped to the safe area
    const rad = (-o.rot * Math.PI) / 180;
    const cs = Math.cos(rad), sn = Math.sin(rad);
    const lx = dx * cs - dy * sn;
    const ly = dx * sn + dy * cs;
    let nw = o.w, nh = o.h, nx = o.x, ny = o.y;
    if (d.mode === 'se') { nw = o.w + lx; nh = o.h + ly; }
    else if (d.mode === 'sw') { nw = o.w - lx; nh = o.h + ly; nx = o.x + lx; }
    else if (d.mode === 'ne') { nw = o.w + lx; nh = o.h - ly; ny = o.y + ly; }
    else if (d.mode === 'nw') { nw = o.w - lx; nh = o.h - ly; nx = o.x + lx; ny = o.y + ly; }
    // The edges opposite the dragged corner stay fixed; limit growth by the moving edge.
    const maxW = Math.min(screenW() - 2 * PAD, d.mode.includes('e') ? screenW() - PAD - o.x : o.x + o.w - PAD);
    const maxH = Math.min(screenH() - 2 * PAD, d.mode.includes('s') ? screenH() - PAD - o.y : o.y + o.h - PAD);
    nw = clamp(Math.round(nw), LIM.MINW, maxW);
    nh = clamp(Math.round(nh), LIM.MINH, maxH);
    if (allowSnap && !o.rot) {
      const sn = snapResize(o, nw, nh, d.mode, w.id, maxW, maxH);
      nw = sn.w; nh = sn.h;
    }
    if (d.mode === 'sw' || d.mode === 'nw') nx = o.x + (o.w - nw);
    if (d.mode === 'ne' || d.mode === 'nw') ny = o.y + (o.h - nh);
    w.x = nx; w.y = ny; w.w = nw; w.h = nh;
    fitWidget(w);
    S.guides = (allowSnap && !o.rot) ? computeGuides(w) : [];
    renderStage();
    updatePropsGeom(w);
  }
}

function updatePropsGeom(w) {
  const el = $('#props');
  if (!el) return;
  ['x', 'y', 'w', 'h', 'rot'].forEach((k) => {
    const inp = el.querySelector('[data-k="' + k + '"]');
    if (inp && document.activeElement !== inp) inp.value = w[k];
  });
}

/* ---- smart snap guides ---- */

const SNAP_PX = 6;

function snapCandidates(w) {
  const xs = [{ pos: PAD }, { pos: screenW() / 2 }, { pos: screenW() - PAD }];
  const ys = [{ pos: PAD }, { pos: screenH() / 2 }, { pos: screenH() - PAD }];
  const pg = page();
  (pg ? pg.widgets : []).forEach((o) => {
    if (!o || o.id === w.id) return;
    xs.push({ pos: o.x }, { pos: o.x + o.w / 2 }, { pos: o.x + o.w });
    ys.push({ pos: o.y }, { pos: o.y + o.h / 2 }, { pos: o.y + o.h });
  });
  return { xs, ys };
}

function nearestSnap(val, list) {
  let best = null;
  for (const c of list) {
    const d = c.pos - val;
    if (Math.abs(d) <= SNAP_PX && (best == null || Math.abs(d) < Math.abs(best))) best = d;
  }
  return best;
}

function snapMove(w, nx, ny) {
  const cand = snapCandidates(w);
  const ax = [nx, nx + w.w / 2, nx + w.w];
  const ay = [ny, ny + w.h / 2, ny + w.h];
  let bx = null, by = null;
  for (const c of cand.xs) for (const a of ax) {
    const d = c.pos - a;
    if (Math.abs(d) <= SNAP_PX && (bx == null || Math.abs(d) < Math.abs(bx))) bx = d;
  }
  for (const c of cand.ys) for (const a of ay) {
    const d = c.pos - a;
    if (Math.abs(d) <= SNAP_PX && (by == null || Math.abs(d) < Math.abs(by))) by = d;
  }
  if (bx != null) nx = Math.round(nx + bx);
  if (by != null) ny = Math.round(ny + by);
  nx = clamp(nx, PAD, screenW() - PAD - w.w);
  ny = clamp(ny, PAD, screenH() - PAD - w.h);
  return { x: nx, y: ny };
}

function snapResize(o, nw, nh, mode, wid, maxW, maxH) {
  const cand = snapCandidates({ id: wid });
  maxW = maxW == null ? screenW() - 2 * PAD : maxW;
  maxH = maxH == null ? screenH() - 2 * PAD : maxH;
  let left = o.x, right = o.x + o.w, top = o.y, bottom = o.y + o.h;
  if (mode.includes('e')) { right = o.x + nw; const d = nearestSnap(right, cand.xs); if (d != null) right += d; nw = clamp(Math.round(right - left), LIM.MINW, maxW); }
  if (mode.includes('w')) { left = o.x + o.w - nw; const d = nearestSnap(left, cand.xs); if (d != null) left += d; nw = clamp(Math.round(right - left), LIM.MINW, maxW); }
  if (mode.includes('s')) { bottom = o.y + nh; const d = nearestSnap(bottom, cand.ys); if (d != null) bottom += d; nh = clamp(Math.round(bottom - top), LIM.MINH, maxH); }
  if (mode.includes('n')) { top = o.y + o.h - nh; const d = nearestSnap(top, cand.ys); if (d != null) top += d; nh = clamp(Math.round(bottom - top), LIM.MINH, maxH); }
  return { w: nw, h: nh };
}

function computeGuides(w) {
  const cand = snapCandidates(w);
  const ax = [w.x, w.x + w.w / 2, w.x + w.w];
  const ay = [w.y, w.y + w.h / 2, w.y + w.h];
  const out = [], seen = new Set();
  for (const c of cand.xs) {
    if (ax.some((a) => Math.abs(a - c.pos) < 0.51)) {
      const p = Math.round(c.pos * 2) / 2;
      if (!seen.has('v' + p)) { seen.add('v' + p); out.push({ axis: 'v', pos: p }); }
    }
  }
  for (const c of cand.ys) {
    if (ay.some((a) => Math.abs(a - c.pos) < 0.51)) {
      const p = Math.round(c.pos * 2) / 2;
      if (!seen.has('h' + p)) { seen.add('h' + p); out.push({ axis: 'h', pos: p }); }
    }
  }
  return out;
}

function onDragEnd() {
  const d = S.drag;
  S.drag = null;
  S.guides = [];
  window.removeEventListener('pointermove', onDragMove);
  if (!d) return;
  if (d.mode === 'move' && !d.moved) return;
  changed();
}

/* ------------------------------------------------------------------ layers & pages events */

function bindLayers() {
  $('#layers').addEventListener('click', (e) => {
    const li = e.target.closest('.layer');
    if (!li) return;
    const id = li.dataset.id;
    const act = e.target.closest('[data-act]');
    if (act) {
      const a = act.dataset.act;
      if (a === 'del') deleteWidget(id);
      else if (a === 'dup') dupWidget(id);
      else if (a === 'up') swapZ(id, 1);
      else if (a === 'down') swapZ(id, -1);
      return;
    }
    S.sel = id;
    renderStage(); renderLayers(); renderProps(); renderThemeTab();
  });
  $('#pageTabs').addEventListener('click', (e) => {
    const del = e.target.closest('[data-delpage]');
    if (del) { deletePage(parseInt(del.dataset.delpage, 10) || 0); return; }
    const add = e.target.closest('#btnAddPageTop');
    if (add) { addPage(); return; }
    const b = e.target.closest('[data-page]');
    if (!b) return;
    S.pageIdx = parseInt(b.dataset.page, 10) || 0;
    S.sel = null;
    renderPages(); renderLayers(); renderStage(); renderProps(); renderThemeTab(); renderPagesTab();
  });
  $('#pageTabs').addEventListener('dblclick', (e) => {
    const b = e.target.closest('[data-page]');
    if (!b || !S.cfg) return;
    const p = S.cfg.pages[parseInt(b.dataset.page, 10)];
    if (!p) return;
    const v = prompt('页面标题（最多 24 字）', p.title || '');
    if (v == null) return;
    p.title = v.trim().slice(0, 24);
    changed({ props: false, layers: false });
    renderPagesTab();
  });
  const snapEl = $('#snapToggle');
  if (snapEl) {
    snapEl.checked = !!S.snap;
    snapEl.addEventListener('change', () => {
      S.snap = snapEl.checked;
      try { localStorage.setItem('pdash.snap', S.snap ? '1' : '0'); } catch (e) { /* ignore */ }
      if (!S.snap) { S.guides = []; if (S.tab === 'design') renderStage(); }
    });
  }
  const orientEl = $('#btnOrient');
  if (orientEl) orientEl.addEventListener('click', rotateOrient);
  $('#zoomIn').addEventListener('click', () => setZoom(S.zoom + 0.1));
  $('#zoomOut').addEventListener('click', () => setZoom(S.zoom - 0.1));
  $('#zoomFit').addEventListener('click', fitZoom);
}

/* ------------------------------------------------------------------ theme events */

function bindThemeTab() {
  $('#cfgName').addEventListener('input', (e) => {
    S.cfg.name = e.target.value;
    scheduleSave();
  });
  $('#themeCards').addEventListener('click', (e) => {
    const c = e.target.closest('[data-theme]');
    if (!c) return;
    S.cfg.theme = c.dataset.theme;
    changed({ props: false, layers: false, pages: false });
    renderThemeTab();
  });
  const tokInputs = [['Bg', 'bg'], ['Card', 'card'], ['Text', 'text'], ['Muted', 'muted'], ['Accent', 'accent']];
  tokInputs.forEach(([K, k]) => {
    const hex = $('#tok' + K + 'Hex'), col = $('#tok' + K);
    const apply = (v, fromPicker) => {
      if (!S.cfg.tokens) S.cfg.tokens = {};
      if (!v) delete S.cfg.tokens[k];
      else {
        const c = readColor(v);
        if (!/^#[0-9a-fA-F]{6}$/.test(c)) { if (!fromPicker) { hex.style.borderColor = 'var(--err)'; toast('颜色格式应为 #RRGGBB', true); } return; }
        S.cfg.tokens[k] = c.toUpperCase();
      }
      hex.style.borderColor = '';
      changed({ props: false, layers: false, pages: false });
      renderThemeTab();
    };
    hex.addEventListener('input', () => apply(hex.value, false));
    col.addEventListener('input', () => apply(col.value, true));
  });
  [['Radius', 'radius'], ['Border', 'border'], ['Alpha', 'cardAlpha']].forEach(([K, k]) => {
    const r = $('#tok' + K);
    r.addEventListener('input', () => {
      if (!S.cfg.tokens) S.cfg.tokens = {};
      S.cfg.tokens[k] = parseInt(r.value, 10) || 0;
      changed({ props: false, layers: false, pages: false, save: false });
      renderThemeTab();
      scheduleSave();
    });
  });
  $$('[data-cleartok]').forEach((b) => b.addEventListener('click', () => {
    if (S.cfg.tokens) { delete S.cfg.tokens[b.dataset.cleartok]; if (!Object.keys(S.cfg.tokens).length) delete S.cfg.tokens; }
    changed({ props: false, layers: false, pages: false });
    renderThemeTab();
  }));
  $('#tokensReset').addEventListener('click', () => {
    delete S.cfg.tokens;
    changed({ props: false, layers: false, pages: false });
    renderThemeTab();
    toast('已恢复为所选主题的默认样式');
  });
  $('#paletteColors').addEventListener('click', (e) => {
    const sw = e.target.closest('.swatch');
    if (!sw) return;
    const c = sw.dataset.color;
    const w = selWidget();
    if (w) {
      const st = ensureStyle(w);
      if (['gauge', 'bar', 'spark'].includes(w.type)) st.accent = c; else st.color = c;
      changed();
    } else {
      if (!S.cfg.tokens) S.cfg.tokens = {};
      S.cfg.tokens.accent = c;
      changed({ props: false, layers: false, pages: false });
    }
    renderThemeTab();
  });
}

/* ------------------------------------------------------------------ pages tab events */

function bindPagesTab() {
  $('#pageList').addEventListener('input', (e) => {
    const row = e.target.closest('[data-pidx]');
    const k = e.target.dataset.pk;
    if (!row || !k) return;
    const p = S.cfg.pages[parseInt(row.dataset.pidx, 10)];
    if (!p) return;
    if (k === 'id') {
      const v = e.target.value.replace(/[^A-Za-z0-9_-]/g, '').slice(0, 15);
      if (v !== e.target.value) e.target.value = v;
      p.id = v;
    } else {
      p.title = e.target.value.slice(0, 24);
    }
    changed({ props: false, layers: false, pages: true, theme: false, device: false });
    if (k === 'title') renderPages();
  });
  $('#pageList').addEventListener('click', (e) => {
    const b = e.target.closest('[data-pact]');
    if (!b) return;
    const idx = parseInt(b.closest('[data-pidx]').dataset.pidx, 10);
    const act = b.dataset.pact;
    const pages = S.cfg.pages;
    if (act === 'up' && idx > 0) { [pages[idx - 1], pages[idx]] = [pages[idx], pages[idx - 1]]; if (S.pageIdx === idx) S.pageIdx = idx - 1; else if (S.pageIdx === idx - 1) S.pageIdx = idx; }
    else if (act === 'down' && idx < pages.length - 1) { [pages[idx + 1], pages[idx]] = [pages[idx], pages[idx + 1]]; if (S.pageIdx === idx) S.pageIdx = idx + 1; else if (S.pageIdx === idx + 1) S.pageIdx = idx; }
    else if (act === 'dup') {
      if (pages.length >= LIM.MAX_PAGES) { toast('最多 ' + LIM.MAX_PAGES + ' 页', true); return; }
      const c = clone(pages[idx]);
      c.id = 'p' + Date.now().toString(36).slice(-5);
      c.title = (c.title || '页面') + ' 副本';
      const used = new Set();
      pages.forEach((p) => p.widgets.forEach((w) => used.add(w.id)));
      c.widgets.forEach((w) => { let n = 1; while (used.has('w' + n)) n++; w.id = 'w' + n; used.add(w.id); });
      pages.splice(idx + 1, 0, c);
    }
    else if (act === 'del') { deletePage(idx); return; }
    renderPagesTab(); renderPages(); renderLayers(); renderProps(); renderStage(); updateHashLine(); scheduleSave(); renderThemeTab();
  });
  $('#btnAddPage').addEventListener('click', () => addPage());
  const bindSetting = (id, key, isChk) => {
    $(id).addEventListener(isChk ? 'change' : 'input', () => {
      const el = $(id);
      let v = isChk ? el.checked : Number(el.value);
      const maxV = (key === 'rotateSec' || key === 'manualPauseSec') ? 600 : 3600;
      if (!isChk) { if (el.value === '' || !isFinite(v)) return; v = clamp(Math.round(v), 0, maxV); if (String(v) !== el.value && document.activeElement === el) el.value = v; }
      S.cfg.settings[key] = v;
      changed({ props: false, layers: false, pages: false, theme: false, device: false });
      if (key === 'chrome') renderStage();
    });
  };
  bindSetting('#setRotate', 'rotateSec', false);
  bindSetting('#setManualPause', 'manualPauseSec', false);
  bindSetting('#setDim', 'dimSec', false);
  bindSetting('#setOff', 'offSec', false);
  bindSetting('#setWake', 'wakeOnData', true);
  bindSetting('#setChrome', 'chrome', true);

  // scenes
  $('#btnAddRule').addEventListener('click', () => {
    S.rules.push({ id: 'r' + Date.now().toString(36), name: '新规则', enabled: true, match: 'all', conditions: [{ metric: 'gpu.pct', op: 'gt', value: 80 }], page: 0, pageId: (S.cfg.pages[0] || {}).id || '', holdSec: 10 });
    renderRules();
  });
  $('#btnSaveRules').addEventListener('click', async () => {
    try {
      const r = await api('/api/scenes', 'PUT', { rules: S.rules });
      S.rules = r.rules || S.rules;
      S.state.scenes = clone(S.rules);
      renderRules();
      toast('场景规则已保存（共 ' + S.rules.length + ' 条）');
    } catch (e) { toast('保存规则失败：' + e.message, true); }
  });
  const el = $('#ruleList');
  el.addEventListener('input', (e) => {
    const t = e.target;
    const ruleEl = t.closest('[data-rule]');
    if (!ruleEl) return;
    const r = S.rules[parseInt(ruleEl.dataset.rule, 10)];
    if (!r) return;
    if (t.dataset.ck) {
      const c = r.conditions[parseInt(t.dataset.cidx, 10)];
      if (!c) return;
      const k = t.dataset.ck;
      if (k === 'value') { const v = Number(t.value); if (isFinite(v)) c.value = v; }
      else if (k === 'text') c.text = t.value;
      else if (k === 'metric') c.metric = t.value;
      else if (k === 'op') { c.op = t.value; renderRules(); }
      return;
    }
    const k = t.dataset.rk;
    if (!k) return;
    if (k === 'enabled') r.enabled = t.checked;
    else if (k === 'name') r.name = t.value;
    else if (k === 'holdSec') { const v = clamp(parseInt(t.value, 10) || 0, 0, 3600); r.holdSec = v; }
    else if (k === 'pageId') {
      r.pageId = t.value;
      r.page = Math.max(0, S.cfg.pages.findIndex((p) => p.id === t.value));
    }
  });
  el.addEventListener('change', (e) => {
    const t = e.target;
    if (t.dataset.rk === 'enabled') {
      const r = S.rules[parseInt(t.closest('[data-rule]').dataset.rule, 10)];
      if (r) r.enabled = t.checked;
    }
    if (t.dataset.ck === 'metric' || t.dataset.ck === 'op') renderRules();
  });
  el.addEventListener('click', (e) => {
    const segB = e.target.closest('[data-rseg] button');
    if (segB) {
      const r = S.rules[parseInt(segB.dataset.rseg, 10)];
      if (r) { r.match = segB.dataset.v; renderRules(); }
      return;
    }
    const del = e.target.closest('[data-rdel]');
    if (del) { S.rules.splice(parseInt(del.dataset.rdel, 10), 1); renderRules(); return; }
    const condDel = e.target.closest('[data-rcondel]');
    if (condDel) {
      const [ri, ci] = condDel.dataset.rcondel.split(':').map(Number);
      if (S.rules[ri]) { S.rules[ri].conditions.splice(ci, 1); renderRules(); }
      return;
    }
    const addCond = e.target.closest('[data-raddcond]');
    if (addCond) {
      const r = S.rules[parseInt(addCond.dataset.raddcond, 10)];
      if (r) { r.conditions.push({ metric: 'cpu.pct', op: 'gt', value: 50 }); renderRules(); }
    }
  });
}

/* ------------------------------------------------------------------ stickers events */

function bindStickers() {
  const drop = $('#dropZone'), input = $('#fileInput');
  drop.addEventListener('click', () => input.click());
  drop.addEventListener('dragover', (e) => { e.preventDefault(); drop.classList.add('over'); });
  drop.addEventListener('dragleave', () => drop.classList.remove('over'));
  drop.addEventListener('drop', (e) => {
    e.preventDefault(); drop.classList.remove('over');
    const files = Array.from(e.dataTransfer.files || []).filter((f) => /^image\//.test(f.type));
    if (files.length) uploadFiles(files);
  });
  input.addEventListener('change', () => {
    const files = Array.from(input.files || []);
    input.value = '';
    if (files.length) uploadFiles(files);
  });
  $('#assetList').addEventListener('click', async (e) => {
    const b = e.target.closest('[data-aact]');
    if (!b) return;
    const id = b.closest('[data-aid]').dataset.aid;
    const act = b.dataset.aact;
    if (act === 'push') {
      b.disabled = true;
      try {
        await api('/api/assets/' + encodeURIComponent(id) + '/push', 'POST', {});
        toast('贴图 ' + id + ' 已上传到副屏');
        await reloadState({ resetCfg: false });
      } catch (err) { toast('上传失败：' + err.message, true); }
      b.disabled = false;
    } else if (act === 'del') {
      if (!confirm('删除贴图 ' + id + '？使用该贴图的组件会显示「贴图缺失」。')) return;
      try {
        await api('/api/assets/' + encodeURIComponent(id), 'DELETE');
        toast('已删除贴图 ' + id);
        await reloadState({ resetCfg: false });
      } catch (err) { toast('删除失败：' + err.message, true); }
    } else if (act === 'use') {
      if (!S.cfg) return;
      const pg = page();
      if (pg.widgets.length >= LIM.MAX_WIDGETS_PAGE) { toast('当前页组件已满', true); return; }
      addWidget('sticker', { asset: id });
      S.tab = 'design';
      activateTab('design');
    }
  });
}

function readFileDataURL(file) {
  return new Promise((resolve, reject) => {
    const r = new FileReader();
    r.onload = () => resolve(r.result);
    r.onerror = () => reject(new Error('读取文件失败'));
    r.readAsDataURL(file);
  });
}

async function uploadFiles(files) {
  const maxDim = parseInt($('#assetMaxDim').value, 10) || 160;
  const push = $('#assetPush').checked;
  let id = $('#assetIdInput').value.trim();
  for (let i = 0; i < files.length; i++) {
    const f = files[i];
    if (f.size > 12 * 1024 * 1024) { toast(f.name + ' 过大（超过 12MB）', true); continue; }
    try {
      const data = await readFileDataURL(f);
      const body = { data, maxDim, push };
      if (id && files.length === 1) body.id = id;
      const r = await api('/api/assets', 'POST', body);
      const a = r.asset;
      if (r.uploaded) toast('已上传 ' + a.id + '（' + a.w + '×' + a.h + '）并同步到副屏');
      else if (r.uploadError) toast('已保存 ' + a.id + '，但上传副屏失败：' + r.uploadError, true, 5000);
      else toast('已保存贴图 ' + a.id + '（' + a.w + '×' + a.h + '，' + (a.size / 1024).toFixed(1) + ' KB）');
    } catch (err) {
      toast('上传 ' + f.name + ' 失败：' + err.message, true, 5000);
    }
    id = '';
    $('#assetIdInput').value = '';
  }
  await reloadState({ resetCfg: false });
}

/* ------------------------------------------------------------------ device tab events */

function bindDeviceTab() {
  $('#btnPing').addEventListener('click', async () => {
    try {
      const r = await api('/api/ping', 'POST', {});
      toast('设备响应正常，往返延迟 ' + r.rttMs.toFixed(1) + ' ms');
    } catch (e) { toast('Ping 失败：' + e.message, true); }
  });
  $('#btnRefreshPorts').addEventListener('click', async () => {
    try { await api('/api/ports'); await reloadState({ resetCfg: false }); toast('串口列表已刷新'); } catch (e) { toast('刷新失败：' + e.message, true); }
  });
  $('#setHz').addEventListener('input', () => {
    const v = parseFloat($('#setHz').value) || 1;
    $('#setHzVal').textContent = v.toFixed(1) + ' 秒';
  });
  $('#btnSaveSettings').addEventListener('click', async () => {
    const sec = Math.min(5, Math.max(0.1, parseFloat($('#setHz').value) || 1));
    const body = {
      dataHz: Math.round((1 / sec) * 1000) / 1000,
      serialPort: $('#setPort').value,
      ble: $('#setBle').checked,
    };
    try {
      const r = await api('/api/settings', 'PUT', body);
      S.settings = clone(r.settings);
      S.state.settings = clone(r.settings);
      toast('设置已保存，正在按新设置重连设备…');
    } catch (e) { toast('保存设置失败：' + e.message, true); }
  });
  $('#pageSwitch').addEventListener('click', async (e) => {
    const b = e.target.closest('[data-gopage]');
    if (!b) return;
    try {
      await api('/api/page', 'POST', { n: parseInt(b.dataset.gopage, 10) });
      toast('已请求副屏切换到第 ' + (parseInt(b.dataset.gopage, 10) + 1) + ' 页');
    } catch (err) { toast('切换失败：' + err.message, true); }
  });
}

/* ------------------------------------------------------------------ tabs, top buttons, ws */

function activateTab(name) {
  S.tab = name;
  $$('#tabs button').forEach((b) => b.classList.toggle('active', b.dataset.tab === name));
  try { history.replaceState(null, '', '#' + name); } catch (e) { /* ignore */ }
  $$('.tabpane').forEach((p) => p.classList.toggle('active', p.id === 'tab-' + name));
  if (name === 'design') { requestAnimationFrame(() => { if (S.zoomAuto) fitZoom(); renderStage(); }); }
  if (name === 'theme') renderThemeTab();
  if (name === 'pages') renderPagesTab();
  if (name === 'stickers') renderAssets();
  if (name === 'device') renderDeviceTab();
}

function bindTop() {
  $('#tabs').addEventListener('click', (e) => {
    const b = e.target.closest('[data-tab]');
    if (b) activateTab(b.dataset.tab);
  });
  $('#btnApply').addEventListener('click', async () => {
    if (!S.cfg || S.busyBtn) return;
    clearTimeout(S.saveTimer);
    S.busyBtn = true;
    renderTop();
    try {
      await saveDraft();
      const r = await api('/api/apply', 'POST', {});
      toast('已应用到副屏：' + (r.pages || S.cfg.pages.length) + ' 页 · 当前第 ' + ((r.page | 0) + 1) + ' 页 · 校验 ' + r.hash);
      await reloadState({ resetCfg: false });
      S.cfg = clone(S.state.draft || S.cfg);
      sanitizeCfg(S.cfg);
      resolveTokens();
      renderAll();
    } catch (e) {
      toast('应用失败：' + e.message, true, 6000);
    } finally {
      S.busyBtn = false;
      renderTop();
    }
  });
  $('#btnRead').addEventListener('click', async () => {
    if (S.busyBtn) return;
    if (S.dirty || (S.state && S.state.draftMeta && S.state.draftMeta.hash !== S.state.appliedHash)) {
      if (!confirm('从设备读取会覆盖当前未应用的草稿，继续吗？')) return;
    }
    S.busyBtn = true;
    renderTop();
    try {
      await api('/api/read', 'POST', {});
      await reloadState({ resetCfg: true });
      toast('已从副屏读取配置并同步为草稿');
    } catch (e) {
      toast('读取失败：' + e.message, true, 6000);
    } finally {
      S.busyBtn = false;
      renderTop();
    }
  });
  window.addEventListener('resize', () => { if (S.zoomAuto && S.tab === 'design') fitZoom(); });
}

let liveRenderPending = false;
function onLive(msg) {
  S.live = msg;
  if (msg.metrics) S.metrics = msg.metrics;
  if (msg.deviceStatus) S.deviceStatus = msg.deviceStatus;
  S.liveAt = Date.now();
  if (msg.deviceAssets) { if (S.state) S.state.deviceAssets = msg.deviceAssets; }
  // push spark history for widgets bound to numeric metrics (throttled per widget)
  if (S.cfg && !S.drag) {
    const pg = page();
    const now = Date.now();
    if (pg) {
      pg.widgets.forEach((w) => {
        if (w.type !== 'spark') return;
        const key = (pg.id || ('p' + S.pageIdx)) + '/' + w.id;
        let hist = S.spark[key];
        if (!hist) { hist = new Array(32).fill(0); S.spark[key] = hist; }
        const last = S.spark['_t_' + key] || 0;
        if (now - last >= 400) {
          S.spark['_t_' + key] = now;
          hist.push(Math.round(ratioOf(w) * 1000));
          if (hist.length > 32) hist.shift();
        }
      });
    }
  }
  if (S.tab === 'design' && !S.drag) renderStage();
  renderTop();
  updateDataBadge();
  if (S.tab === 'device') renderDeviceTab();
  else { updateDeviceLite(); }
  if (S.tab === 'stickers' && msg.deviceAssets) renderAssets();
  updatePageSwitch();
}

function updateDataBadge() {
  const b = $('#dataBadge');
  if (!b) return;
  const live = S.wsOk && Date.now() - S.liveAt < 4000;
  b.className = 'badge ' + (live ? 'live' : 'sim');
  b.textContent = live ? '实时数据' : '模拟数据';
}

function updateDeviceLite() {
  // Update the page switch highlight & device tab inputs only if needed (cheap).
  const st = S.deviceStatus || {};
  const sw = $('#pageSwitch');
  if (sw) {
    const cur = st.page != null ? (st.page | 0) : -1;
    $$('[data-gopage]', sw).forEach((b) => b.classList.toggle('primary', parseInt(b.dataset.gopage, 10) === cur));
  }
  if (S.settings) {
    const ports = (S.live && S.live.ports) || (S.state && S.state.ports) || [];
    const port = $('#setPort');
    if (port && document.activeElement !== port) {
      const cur = S.settings.serialPort || 'auto';
      const opts = [['auto', '自动发现（优先 USB，其次蓝牙）'], ['off', '关闭 USB 串口']].concat(ports.map((p) => [p.name, p.name + ' · ' + (p.product || (p.isUSB ? 'USB' : '串口')) + (p.isPassport ? '  ★ Passport' : '')]));
      if (!opts.some(([v]) => v === cur)) opts.push([cur, cur]);
      const html = opts.map(([v, n]) => '<option value="' + esc(v) + '"' + (v === cur ? ' selected' : '') + '>' + esc(n) + '</option>').join('');
      if (port.dataset.html !== html) { port.innerHTML = html; port.dataset.html = html; }
    }
  }
}

function updatePageSwitch() {
  const st = S.deviceStatus || {};
  const sw = $('#pageSwitch');
  if (!sw) return;
  const applied = (S.state && S.state.applied) || S.cfg;
  if (!applied) return;
  const cur = st.page != null ? (st.page | 0) : -1;
  const want = applied.pages.map((p, i) => i).join(',') + '|' + cur;
  if (sw.dataset.sig === want) return;
  sw.dataset.sig = want;
  sw.innerHTML = applied.pages.map((p, i) => '<button class="btn small' + (i === cur ? ' primary' : '') + '" data-gopage="' + i + '">' + (i + 1) + '. ' + esc(p.title || p.id) + '</button>').join('');
}

function connectWS() {
  let ws;
  try {
    const proto = location.protocol === 'https:' ? 'wss:' : 'ws:';
    ws = new WebSocket(proto + '//' + location.host + '/api/ws');
  } catch (e) {
    setTimeout(connectWS, 2000);
    return;
  }
  ws.onopen = () => { S.wsOk = true; updateDataBadge(); };
  ws.onmessage = (ev) => {
    try {
      const msg = JSON.parse(ev.data);
      if (msg.type === 'live') onLive(msg);
    } catch (e) { /* ignore */ }
  };
  ws.onclose = () => {
    S.wsOk = false;
    updateDataBadge();
    setTimeout(connectWS, 1500);
  };
  ws.onerror = () => { try { ws.close(); } catch (e) { /* ignore */ } };
}

/* ------------------------------------------------------------------ boot */

async function boot() {
  bindTop();
  bindStage();
  bindLayers();
  bindThemeTab();
  bindPagesTab();
  bindStickers();
  bindDeviceTab();
  bindProps();
  setInterval(updateDataBadge, 1000);
  try {
    const d = await api('/api/state');
    applyState(d, { resetCfg: true });
  } catch (e) {
    document.body.insertAdjacentHTML('beforeend', '<div style="position:fixed;inset:0;display:grid;place-items:center;background:var(--bg);z-index:200;text-align:center;padding:20px"><div><h2>无法连接主机后端</h2><p class="sub">' + esc(e.message) + '</p><p class="sub">请确认 passport-dash 进程正在运行，然后刷新页面。</p></div></div>');
    return;
  }
  const tabFromHash = () => (location.hash || '').replace('#', '');
  const validTabs = ['design', 'theme', 'pages', 'stickers', 'device'];
  if (validTabs.includes(tabFromHash())) activateTab(tabFromHash());
  window.addEventListener('hashchange', () => { if (validTabs.includes(tabFromHash())) activateTab(tabFromHash()); });
  connectWS();
}

boot();
