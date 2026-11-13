// 「回線と公平さ」の画面（M3c）：範囲（1時間〜30日）の中に終わった試合から、ATD の前と後・巻き戻しの量の分かれ方・
// 申告と推定の差・入力の推測の外れ方・人の回線の平均を出す（/fairness）。範囲を変えたときと、1分ごとに読み直す。
import { getJson, el, setFacts, fmtNum, fmtDuration } from './api.js';
import { BarChart } from './charts.js';

const $ = (id) => document.getElementById(id);
const RANGES = ['1h', '6h', '24h', '7d', '30d'];
const TICK_MS = 1000 / 60;
const REWIND_LABELS = Array.from({ length: 16 }, (_, i) => (i < 15 ? String(i) : '15+'));

let wired = false;
let loopGen = 0;
let timers = [];
let range = '24h';
let rewindChart = null, atdChart = null;

function load(key, def) { try { return localStorage.getItem(key) || def; } catch (e) { return def; } }
function save(key, value) { try { localStorage.setItem(key, value); } catch (e) { /* 残せない所でも動く */ } }

export function start(ctx) {
  range = RANGES.includes(load('fa-range', '24h')) ? load('fa-range', '24h') : '24h';
  if (!wired) {
    wired = true;
    $('fa-ranges').addEventListener('click', (e) => {
      const r = e.target.dataset && e.target.dataset.range;
      if (!r || r === range) return;
      range = r;
      save('fa-range', r);
      begin(ctx);
    });
  }
  rewindChart = new BarChart($('fa-rewind'), REWIND_LABELS, [{ label: '人' }, { label: 'ボット' }], { unit: '%' });
  atdChart = new BarChart($('fa-atd'), ['ATD あり', 'ATD なし（計測）'], [{ label: '前' }, { label: '後' }], { unit: 'ms' });
  begin(ctx);
}

export function stop() {
  ++loopGen;
  timers.forEach(clearTimeout);
  timers = [];
  if (rewindChart) rewindChart.destroy();
  if (atdChart) atdChart.destroy();
  rewindChart = atdChart = null;
}

/// 読み直しを始め直す（範囲を変えたとき）
function begin(ctx) {
  for (const b of $('fa-ranges').querySelectorAll('button')) b.classList.toggle('active', b.dataset.range === range);
  const my = ++loopGen;
  timers.forEach(clearTimeout);
  timers = [];
  const tick = async () => {
    await refresh(ctx, my);
    if (my === loopGen) timers.push(setTimeout(tick, 60000));
  };
  tick();
}

/// 数字の札1枚
function kpi(label, value, sub, cls = '') {
  return el('div', { class: 'kpi' }, [
    el('div', { class: 'label', text: label }),
    el('div', { class: 'value ' + cls, text: value }),
    el('div', { class: 'sub', text: sub }),
  ]);
}

const pct = (part, whole) => (whole > 0 ? (part * 100) / whole : null);

async function refresh(ctx, my) {
  try {
    const f = await getJson(`/fairness?range=${range}`);
    if (my !== loopGen) return;
    render(f);
    ctx.onOk();
  } catch (e) { if (my === loopGen) ctx.onError(e); }
}

function render(f) {
  $('fa-note').textContent = f.matches
    ? `範囲の中に終わった ${f.matches} 試合から数えています。`
    : 'この範囲に終わった試合はありません。';

  const on = f.atd.on, off = f.atd.off, h = f.view.humans, b = f.view.bots, g = f.guess;
  const cut = on.raw_diff_ms > 0 ? (1 - on.eff_diff_ms / on.raw_diff_ms) * 100 : null;
  const clampPct = pct(h.clamped, h.declared);
  $('fa-kpis').replaceChildren(
    kpi('ATD の差（前 → 後）', on.ticks ? `${fmtNum(on.raw_diff_ms, 1)} → ${fmtNum(on.eff_diff_ms, 1)} ms` : '-',
      on.ticks ? `交戦 ${fmtDuration(on.ticks / 60)}・${cut === null ? '-' : fmtNum(cut) + '% 縮んだ'}` : '交戦した組がありません'),
    kpi('申告と推定の差（人）', h.declared ? `${fmtNum(h.abs_avg_ticks, 2)} tick` : '-',
      h.declared ? `約 ${fmtNum(h.abs_avg_ticks * TICK_MS)} ms・符号つきの平均 ${fmtNum(h.diff_avg_ticks, 2)} tick` : '申告のある射撃がありません'),
    kpi('申告を引き戻した（人）', clampPct === null ? '-' : `${fmtNum(clampPct, 1)}%`,
      h.declared ? `${h.clamped} / ${h.declared} 発` : '申告のある射撃がありません', clampPct !== null && clampPct >= 5 ? 'warn' : ''),
    kpi('推測した向きの誤差', g.judged ? `${fmtNum(g.aim_err_deg, 2)}°` : '-',
      g.judged ? `採点 ${g.judged}・1度を超えた ${fmtNum(pct(g.aim_miss, g.judged), 1)}%` : '採点した推測がありません'),
  );

  // 巻き戻しの量は、人とボットそれぞれの射撃の数に対する割合で並べる（数が違っても形を比べられるように）
  const share = (v) => {
    const total = v.rewind.reduce((a, x) => a + x, 0);
    return v.rewind.map((x) => (total > 0 ? (x * 100) / total : 0));
  };
  rewindChart.set([share(h), share(b)]);
  atdChart.set([
    [on.ticks ? on.raw_diff_ms : null, off.ticks ? off.raw_diff_ms : null],
    [on.ticks ? on.eff_diff_ms : null, off.ticks ? off.eff_diff_ms : null],
  ]);

  const viewRow = (name, v) => el('tr', {}, [
    el('td', { text: name }),
    el('td', { text: String(v.players) }),
    el('td', { text: String(v.shots) }),
    el('td', { text: String(v.declared) }),
    el('td', { text: String(v.clamped) }),
    el('td', { text: v.declared ? `${fmtNum(v.diff_avg_ticks, 2)} tick` : '申告なし' }),
    el('td', { text: v.declared ? `${fmtNum(v.abs_avg_ticks, 2)} tick` : '-' }),
  ]);
  $('fa-view').replaceChildren(viewRow('人', h), viewRow('ボット', b));

  const n = f.net;
  setFacts($('fa-net'), [
    ['人数（人の席）', `${n.players} 席`],
    ['RTT の平均', n.players ? `${fmtNum(n.rtt_avg_ms)} ms` : '-'],
    ['上りのロス', n.players ? `${fmtNum(n.up_loss_pct, 1)}%` : '-'],
    ['下りのロス（申告）', n.players ? `${fmtNum(n.down_loss_pct, 1)}%` : '-'],
    ['揺れ（申告）', n.players ? `${fmtNum(n.jitter_ms, 1)} ms` : '-'],
    ['入力を推測した', `${g.guesses} tick（待った ${g.holds} tick）`],
    ['推測の外れ', g.judged ? `移動 ${fmtNum(pct(g.move_miss, g.judged), 1)}%・射撃 ${fmtNum(pct(g.fire_miss, g.judged), 1)}%・向き ${fmtNum(pct(g.aim_miss, g.judged), 1)}%` : '-'],
  ]);
}