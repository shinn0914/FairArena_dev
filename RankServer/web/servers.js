// 「サーバー」の画面：機械か1つのサービスを選び、今の数字と、1時間〜30日の履歴のグラフを出す。
// 今の数字は2秒ごと。1時間のグラフは毎秒の値を足していき、6時間より長い範囲は1分ごとに読み直す。
import { getJson, el, setFacts, fmtNum, fmtMb, serviceName, sortServices, KIND_NAMES, STATE_NAMES } from './api.js';
import { LineChart, toPoints } from './charts.js';

const $ = (id) => document.getElementById(id);
const HOUR_MS = 60 * 60 * 1000;
const RANGES = { '1h': '1時間', '6h': '6時間', '24h': '24時間', '7d': '7日', '30d': '30日' };

/// 値の名前の、画面での名前・単位・小数のけた
const FIELDS = {
  cpu_pct: ['CPU', '%', 1], rss_mb: ['メモリ', 'MB', 1], steal_pct: ['スチール', '%', 1],
  mem_used_mb: ['使っているメモリ', 'MB', 0], mem_total_mb: ['メモリの全部', 'MB', 0],
  disk_free_mb: ['ディスクの空き', 'MB', 0], disk_total_mb: ['ディスクの全部', 'MB', 0],
  net_rx_kbps: ['受信', 'KB/秒', 1], net_tx_kbps: ['送信', 'KB/秒', 1],
  loop_hz: ['ループ', '回/秒', 1], work_avg_ms: ['処理時間の平均', 'ms', 2], work_max_ms: ['処理時間の最大', 'ms', 2],
  over_budget: ['予算を超えたループ', '回/秒', 0], sessions: ['試合', '', 0], pending: ['予約中', '', 0],
  players: ['遊んでいる人', '人', 0], accepting: ['受付中', '', 0], in_kbps: ['受信', 'KB/秒', 1], out_kbps: ['送信', 'KB/秒', 1],
  in_pps: ['受信', 'パケット/秒', 0], out_pps: ['送信', 'パケット/秒', 0], starve: ['入力の推測', '回/秒', 0], hold: ['入力の待ち', '回/秒', 0],
  clients: ['つないでいる人', '人', 0], mm_connected: ['マッチメイカーにつながっている', '', 0],
  queued_duel: ['並び（1対1）', '人', 0], queued_team: ['並び（2対2）', '人', 0], queued_ffa: ['並び（個人戦）', '人', 0],
  matched: ['組めた', '人/秒', 1], rej_version: ['断った（版）', '人/秒', 1], rej_mode: ['断った（モード）', '人/秒', 1],
  rej_no_server: ['断った（置けない）', '人/秒', 1], rej_maintenance: ['断った（受付停止）', '人/秒', 1],
  lobbies: ['ロビー', '', 0], servers: ['ゲームサーバー', '', 0], tickets: ['券', '枚', 0], waiting: ['相手を待つ券', '枚', 0],
  placing: ['置いている途中', '試合', 0], matches: ['組めた', '試合/秒', 1], failed: ['置けなかった', '試合/秒', 1],
  maintenance: ['受付停止', '', 0], max_sessions: ['中継の上限', '本', 0], msgs_up: ['上り', '件/秒', 0], msgs_down: ['下り', '件/秒', 0],
  kb_up: ['上り', 'KB/秒', 1], kb_down: ['下り', 'KB/秒', 1], dropped: ['上限で捨てた', '件/秒', 0], rejected: ['上限で断った', '本/秒', 0],
  stun: ['STUN の返事', '件/秒', 0],
  active: ['つなぎ数', '本', 0], reading: ['読んでいる', '本', 0], writing: ['書いている', '本', 0], waiting: ['待っている', '本', 0],
  accepts_ps: ['受けた接続', '本/秒', 1], requests_ps: ['要求', '件/秒', 1],  
};

/// 線の決め方：f は値の名前、max なら DB の「最大」の列を使う、dbOnly なら 1時間（毎秒の値）では出さない
const line = (f, label, more = {}) => Object.assign({ f, label }, more);
const CPU = { title: 'CPU（%、1コアを使い切ると 100）', lines: [line('cpu_pct', '平均'), line('cpu_pct', '最大', { max: true, dbOnly: true, dashed: true })] };
const MEM = { title: 'メモリ（MB）', lines: [line('rss_mb', 'メモリ')] };
const CHARTS = {
  host: [
    { title: '機械の CPU（%）', max: 100, lines: [line('cpu_pct', '平均'), line('cpu_pct', '最大', { max: true, dbOnly: true, dashed: true }), line('steal_pct', 'スチール')] },
    { title: '機械のメモリ（MB）', lines: [line('mem_used_mb', '使っている'), line('mem_total_mb', '全部', { dashed: true })] },
    { title: 'ディスクの空き（MB）', lines: [line('disk_free_mb', '空き')] },
    { title: '送受信（KB/秒）', lines: [line('net_rx_kbps', '受信'), line('net_tx_kbps', '送信')] },
  ],
  gameserver: [
    CPU, MEM,
    { title: 'ループ（回/秒）', lines: [line('loop_hz', 'ループ')] },
    { title: '処理時間（ms、1 tick は 16.7）', lines: [line('work_avg_ms', '平均'), line('work_max_ms', '最大', { max: true })] },
    { title: '予算を超えたループ（回/秒）', lines: [line('over_budget', '回数', { max: true })] },
    { title: '試合と人数', lines: [line('sessions', '試合'), line('players', '人数'), line('pending', '予約中')] },
    { title: '送受信（KB/秒）', lines: [line('in_kbps', '受信'), line('out_kbps', '送信')] },
    { title: '入力の推測と待ち（回/秒）', lines: [line('starve', '推測'), line('hold', '待ち')] },
  ],
  lobby: [
    CPU, MEM,
    { title: 'つないでいる人', lines: [line('clients', '人')] },
    { title: '並んでいる人', lines: [line('queued_duel', '1対1'), line('queued_team', '2対2'), line('queued_ffa', '個人戦')] },
    { title: '組めた・断った（人/秒）', lines: [line('matched', '組めた'), line('rej_version', '版'), line('rej_mode', 'モード'),
                                             line('rej_no_server', '置けない'), line('rej_maintenance', '受付停止')] },
  ],
  matchmaker: [
    CPU, MEM,
    { title: '券', lines: [line('tickets', '持っている'), line('waiting', '相手を待つ'), line('placing', '置いている途中')] },
    { title: '組めた・置けなかった（試合/秒）', lines: [line('matches', '組めた'), line('failed', '置けなかった')] },
  ],
  relay: [
    CPU, MEM,
    { title: '中継の本数', lines: [line('sessions', '中継中'), line('max_sessions', '上限', { dashed: true })] },
    { title: '量（KB/秒）', lines: [line('kb_up', '上り'), line('kb_down', '下り')] },
    { title: '上限に当たった数', lines: [line('rejected', '断った接続'), line('dropped', '捨てたメッセージ')] },
    { title: 'STUN の返事（件/秒）', lines: [line('stun', '返事')] },
  ],
  nginx: [
    { title: 'nginx のつなぎ数', lines: [line('active', '全部'), line('reading', '読んでいる'), line('writing', '書いている'), line('waiting', '待っている')] },
    { title: 'nginx の要求（1秒あたり）', lines: [line('requests_ps', '要求'), line('accepts_ps', '受けた接続')] },
  ],  
};

let gen = 0;
let timers = [];
let target = 'host';     // "host"・"nginx" か、"gameserver:7800" のような種類とポート
let range = '1h';
let charts = [];         // [{ def: グラフの決め方, lines: 出している線, chart: LineChart }]
let lastTs = 0;          // 1時間のグラフに足した最後の時刻
let seriesAt = 0;        // 履歴を最後に読んだ時刻
let busy = false;        // 読んでいる途中（2秒ごとの読み直しと、選び直した直後の読み直しが重ならないように）
let ctxNow = null;

export function start(ctx) {
  const my = ++gen;
  ctxNow = ctx;
  try {
    target = localStorage.getItem('sv-target') || 'host';
    range = localStorage.getItem('sv-range') || '1h';
  } catch (e) { /* 残せない所でも動く */ }
  if (!RANGES[range]) range = '1h';
  markRange();
  repeat(my, () => refresh(ctx, my), 2000);
}

export function stop() {
  ++gen;
  timers.forEach(clearTimeout);
  timers = [];
  dropCharts();
}

function repeat(my, f, ms) {
  const tick = async () => {
    await f();
    if (my === gen) timers.push(setTimeout(tick, ms));
  };
  tick();
}

function dropCharts() {
  charts.forEach((c) => c.chart.destroy());
  charts = [];
  $('sv-charts').replaceChildren();
}

function remember() {
  try { localStorage.setItem('sv-target', target); localStorage.setItem('sv-range', range); } catch (e) { /* なくてもよい */ }
}

function markRange() {
  for (const b of $('sv-ranges').querySelectorAll('button')) b.classList.toggle('active', b.dataset.range === range);
}

/// 見るもの・範囲を変えたら、グラフを作り直して履歴を読み直す
function reload() {
  remember();
  markRange();
  dropCharts();
  seriesAt = 0;
  if (ctxNow) refresh(ctxNow, gen);   // 2秒を待たずに読み直す
}

$('sv-target').addEventListener('change', (e) => { target = e.target.value; reload(); });
$('sv-ranges').addEventListener('click', (e) => {
  const r = e.target.dataset && e.target.dataset.range;
  if (r && RANGES[r]) { range = r; reload(); }
});

async function refresh(ctx, my) {
  if (busy) return;
  busy = true;
  try {
    const [svc, host, ng] = await Promise.all([getJson('/services/live'), getJson('/host/live'), getJson('/nginx/live')]);
    if (my !== gen) return;
    const services = sortServices(svc.services);
    fillTargets(services, ng.values !== null);
    const kind = target.split(':')[0];   // "host"・"nginx" はそのまま
    const cur = target === 'host' ? { values: host.values, last: host.last }
              : target === 'nginx' ? { values: ng.values, last: ng.last }    
                                  : services.find((s) => `${s.kind}:${s.port}` === target);
    renderValues(kind, cur, host);

    if (!charts.length) {
      await loadSeries(kind, my);
    } else if (range === '1h') {
      if (cur && cur.values && cur.last > lastTs) {   // 毎秒の値を足していく
        lastTs = cur.last;
        for (const c of charts) c.chart.append(cur.last, c.lines.map((l) => cur.values[l.f]), HOUR_MS);
      }
    } else if (Date.now() - seriesAt > 60000) {
      await loadSeries(kind, my);
    }
    ctx.onOk();
  } catch (e) {
    ctx.onError(e);
  } finally {
    busy = false;
  }
}

/// 見るものの選び肢を、今のサービスの一覧に合わせる（選んでいる物は残す。nginx は読めているときだけ）
function fillTargets(services, hasNginx) {
  const sel = $('sv-target');
  const want = ['host', ...(hasNginx ? ['nginx'] : []), ...services.map((s) => `${s.kind}:${s.port}`)];
  if (!want.includes(target)) want.push(target);   // 今つながっていないサービスも、DB の履歴は見られる
  const have = Array.from(sel.options).map((o) => o.value);
  if (have.join() !== want.join()) {
    sel.replaceChildren();
    for (const v of want) {
      const [kind, port] = v.split(':');
      sel.appendChild(el('option', { value: v, text: port ? serviceName(kind, port) : KIND_NAMES[kind] }));
    }
  }
  sel.value = target;
}

/// 今の数字の表
function renderValues(kind, cur, host) {
  const [k, port] = target.split(':');
  const name = port ? serviceName(k, port) : KIND_NAMES[k];
  let title = name;
  if (cur && cur.state) title += `（${STATE_NAMES[cur.state] || cur.state}・起動し直し ${cur.restarts} 回・版 ${cur.client_version}/${cur.internal_version}・ビルド ${cur.build}）`;
  $('sv-title').textContent = title;
  const values = cur && cur.values;
  if (!values) { setFacts($('sv-values'), [['数字', 'まだ届いていません']]); return; }
  const pairs = [];
  const order = Object.keys(FIELDS);   // JSON の中は名前の順なので、FIELDS の並び（意味の近い順）に並べ直す
  const entries = Object.entries(values).sort((a, b) => order.indexOf(a[0]) - order.indexOf(b[0]));
  for (const [f, v] of entries) {
    const [label, unit, digits] = FIELDS[f] || [f, '', 2];
    pairs.push([label, unit === 'MB' ? fmtMb(v) : `${fmtNum(v, digits)} ${unit}`.trim()]);
  }
  if (kind === 'host' && host.cores && host.cores.length)
    pairs.push(['コアごとの CPU', host.cores.map((c) => `${fmtNum(c, 0)}%`).join('・')]);
  if (kind === 'host' && host.cpu_24h_avg_pct !== null)
    pairs.push(['24時間の平均 CPU', `${fmtNum(host.cpu_24h_avg_pct, 1)}%（ベースライン ${fmtNum(host.cpu_baseline_pct)}%）`]);
  setFacts($('sv-values'), pairs);
}

/// 履歴を読んで、グラフを作り直す（作ってなければ作る）
async function loadSeries(kind, my) {
  const asked = target + ' ' + range;   // 読んでいる間に選び直されたら、この返事は使わない
  const path = target.includes(':') ? `/services/${target.replace(':', '/')}?range=${range}` : `/${target}?range=${range}`;   // /host・/nginx
  let s;
  try {
    s = await getJson(path);
  } catch (e) {
    if (String(e.message).includes('404')) { s = { t: [], series: {}, max: {}, step_ms: 1000 }; }   // まだ毎秒の値が無い
    else throw e;
  }
  let waits = null;
  if (kind === 'lobby') waits = await getJson(`/lobby?range=${range}`);
  if (my !== gen || asked !== target + ' ' + range) return;
  seriesAt = Date.now();
  lastTs = s.t.length ? s.t[s.t.length - 1] : 0;
  const withDate = range === '7d' || range === '30d';
  $('sv-note').textContent = s.t.length
    ? `${RANGES[range]}・${fmtNum(s.step_ms / 1000)} 秒ごとの点（${s.t.length} 点）${range === '1h' ? '' : '。「平均」はまとめた間の平均、「最大」は一番大きい値'}`
    : `${RANGES[range]}の値はまだありません`;
  if (waits) $('sv-note').textContent += `。待ち時間 中央値 ${fmtNum(waits.waits.p50_ms)} ms・95% ${fmtNum(waits.waits.p95_ms)} ms（${waits.waits.count} 人）`;

  if (!charts.length) {
    for (const def of CHARTS[kind] || []) {
      const lines = def.lines.filter((l) => !(l.dbOnly && range === '1h'));
      const canvas = el('canvas');
      const box = el('section', {}, [el('h2', { text: def.title }), el('div', { class: 'chart' }, [canvas])]);
      $('sv-charts').appendChild(box);
      charts.push({ def, lines, chart: new LineChart(canvas, lines.map((l) => ({ label: l.label, dashed: l.dashed })), { max: def.max }) });
    }
  }
  for (const c of charts) {
    c.chart.set(c.lines.map((l) => toPoints(s.t, (l.max ? s.max : s.series)[l.f] || [], s.step_ms)), withDate);
  }
}