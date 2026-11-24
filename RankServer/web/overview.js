// 「概要」の画面：サービスごとの生死、機械、試合と並び、CPU の費用、今月の費用の見積もり、検知、機械の1時間のグラフ、通信量、最近の出来事。
// 2秒ごとに /summary/live と /host/live、10秒ごとに /events、30秒ごとに /detections（24時間）、
// 60秒ごとに /traffic（7日間）と /cost（今月）を読む。
import { getJson, el, setFacts, fmtTime, fmtAgo, fmtNum, fmtMb, serviceName, sourceName, sortServices,
         STATE_NAMES, LEVEL_NAMES, DETECT_SHORT, seatName } from './api.js';
import { LineChart, toPoints } from './charts.js';
import { renderTrafficStats } from './traffic.js';

const $ = (id) => document.getElementById(id);
const HOUR_MS = 60 * 60 * 1000;
const COST_WARN = 7;    // 24時間の平均 CPU（%）がこれ以上で注意（設計書 4節）
const YEN_PER_USD = 150;   // 今月の費用を円でも出すときの換算（A3。おおよその値）

let gen = 0;            // 画面を開いた回数。閉じた後に返ってきた返事を捨てるため
let timers = [];
let cpuChart = null, memChart = null, lastHostTs = 0;

export async function start(ctx) {
  const my = ++gen;
  cpuChart = new LineChart($('ov-cpu'), [{ label: 'CPU（%）' }], { max: 100 });
  memChart = new LineChart($('ov-mem'), [{ label: '使っている（MB）' }]);
  try {
    const h = await getJson('/host?range=1h');
    if (my !== gen) return;
    cpuChart.set([toPoints(h.t, h.series.cpu_pct, h.step_ms)]);
    memChart.set([toPoints(h.t, h.series.mem_used_mb, h.step_ms)]);
    lastHostTs = h.t.length ? h.t[h.t.length - 1] : 0;
  } catch (e) { ctx.onError(e); }
  repeat(my, () => refresh(ctx, my), 2000);
  repeat(my, () => refreshEvents(ctx, my), 10000);
  repeat(my, () => refreshDetect(ctx, my), 30000);  
  repeat(my, () => refreshTraffic(ctx, my), 60000);   // 通信量（A1）
  repeat(my, () => refreshMonthCost(ctx, my), 60000);   // 今月の費用の見積もり（A3）  
}

export function stop() {
  ++gen;
  timers.forEach(clearTimeout);
  timers = [];
  if (cpuChart) cpuChart.destroy();
  if (memChart) memChart.destroy();
  cpuChart = memChart = null;
}

/// f を今すぐ、その後 ms ごとに呼ぶ（画面を閉じたら止まる）
function repeat(my, f, ms) {
  const tick = async () => {
    await f();
    if (my === gen) timers.push(setTimeout(tick, ms));
  };
  tick();
}

async function refresh(ctx, my) {
  try {
    const [sum, host] = await Promise.all([getJson('/summary/live'), getJson('/host/live')]);
    if (my !== gen) return;
    renderServices(sum.services, sum.now);
    renderHost(sum.host, sum.nginx);
    const t = sum.totals;
    setFacts($('ov-totals'), [
      ['試合', `${fmtNum(t.matches)} 試合`], ['遊んでいる人', `${fmtNum(t.players)} 人`],
      ['並んでいる人', `${fmtNum(t.queued)} 人`], ['中継中', `${fmtNum(t.relay_sessions)} 本`],
    ]);
    renderCost(sum.cpu_24h_avg_pct, sum.cpu_baseline_pct);
    $('ov-counts').textContent = `注意 ${sum.events_24h.warn}・警告 ${sum.events_24h.alert}`;
    if (host.values && host.last > lastHostTs) {
      lastHostTs = host.last;
      cpuChart.append(host.last, [host.values.cpu_pct], HOUR_MS);
      memChart.append(host.last, [host.values.mem_used_mb], HOUR_MS);
    }
    ctx.onOk();
  } catch (e) { ctx.onError(e); }
}

function renderServices(services, now) {
  const box = $('ov-services');
  box.replaceChildren();
  if (!services.length) {
    box.appendChild(el('p', { class: 'note', text: 'まだどのサーバーもつながっていません。' }));
    return;
  }
  for (const s of sortServices(services)) {
    const when = s.state === 'up' ? `動いて ${fmtAgo(s.since, now)}` : `${fmtAgo(s.since, now)}前から`;
    box.appendChild(el('div', { class: 'card ' + s.state }, [
      el('div', { class: 'card-head' }, [
        el('strong', { text: serviceName(s.kind, s.port) }),
        el('span', { class: 'pill ' + s.state, text: STATE_NAMES[s.state] || s.state }),
      ]),
      el('div', { class: 'muted', text: when }),
      el('div', { text: `CPU ${fmtNum(s.cpu_pct, 1)}%・メモリ ${fmtMb(s.rss_mb)}` }),
      el('div', { class: s.restarts > 0 ? 'warn' : 'muted', text: `起動し直し ${s.restarts} 回` }),
    ]));
  }
}

function renderHost(h, nginx) {
  if (!h) { setFacts($('ov-host'), [['機械', 'まだ読めていません']]); return; }
  const memPct = h.mem_total_mb > 0 ? h.mem_used_mb * 100 / h.mem_total_mb : 0;
  const diskPct = h.disk_total_mb > 0 ? h.disk_free_mb * 100 / h.disk_total_mb : 100;
  const pairs = [
    ['CPU', `${fmtNum(h.cpu_pct, 1)}%`],
    ['メモリ', `${fmtMb(h.mem_used_mb)} / ${fmtMb(h.mem_total_mb)}（${fmtNum(memPct)}%）`, memPct >= 90 ? 'alert' : ''],
    ['ディスクの空き', `${fmtMb(h.disk_free_mb)} / ${fmtMb(h.disk_total_mb)}（${fmtNum(diskPct)}%）`, diskPct < 10 ? 'alert' : ''],
  ];
  if (nginx) pairs.push(['nginx', `つなぎ ${fmtNum(nginx.active)}・要求 ${fmtNum(nginx.requests_ps, 1)} 件/秒`]);   // EC2 だけ
  setFacts($('ov-host'), pairs);
}

function renderCost(avg, baseline) {
  const p = $('ov-cost');
  if (avg === null || avg === undefined) {
    p.textContent = 'まだ 1 分の値がありません';
    p.className = 'big muted';
    return;
  }
  p.textContent = `${fmtNum(avg, 1)}%（ベースライン ${fmtNum(baseline)}%）`;
  p.className = 'big ' + (avg >= baseline ? 'alert' : avg >= COST_WARN ? 'warn' : 'ok');
}

/// 検知（24時間に終わった試合のまとめと、いちばん新しい検知）
async function refreshDetect(ctx, my) {
  try {
    const r = await getJson('/detections?range=24h&limit=1');
    if (my !== gen) return;
    const h = r.stats.humans, b = r.stats.bots;
    const lines = (side) => side.kinds.reduce((a, k) => a + k.lines, 0);
    const hl = lines(h), bl = lines(b), d = r.detections[0];
    setFacts($('ov-detect'), [
      ['線を越えた人の席', `${hl} 席（数えた ${h.seats} 席）`, hl ? 'alert' : h.seats ? 'ok' : ''],
      ['線を越えたボットの席', `${bl} 席（数えた ${b.seats} 席）`, bl ? 'warn' : ''],
      ['いちばん新しい検知', d ? `${fmtTime(d.ts)}・${DETECT_SHORT[d.kind] || d.kind}・${seatName(d.seat, d.bot)}` : 'なし'],
    ]);
  } catch (e) { ctx.onError(e); }
}

/// 今月の転送量と費用の見積もり（A3）。料金は RankServer/Pricing.h（確かめた日も返ってくる）
async function refreshMonthCost(ctx, my) {
  try {
    const c = await getJson('/cost');
    if (my !== gen) return;
    const usd = (v) => `$${fmtNum(v, 2)}`;
    const left = Math.max(0, c.free_gb - c.tx_gb);
    setFacts($('ov-month'), [
      ['外への転送（今まで）', `${fmtNum(c.tx_gb, 2)} GB（無料の ${fmtNum(c.free_gb)} GB の残り ${fmtNum(left, 1)} GB）`],
      ['月末までの見込み', `${fmtNum(c.month_tx_gb, 1)} GB`, c.month_tx_gb > c.free_gb ? 'warn' : ''],
      ['今までの費用', `${usd(c.so_far.total)}（EC2 ${usd(c.so_far.ec2)}・IPv4 ${usd(c.so_far.ipv4)}・ディスク ${usd(c.so_far.ebs)}・` +
        `転送 ${usd(c.so_far.transfer)}・CPU の超過 ${usd(c.so_far.cpu)}）`],
      ['月の見込み', `${usd(c.month.total)}（約 ${fmtNum(c.month.total * YEN_PER_USD)} 円）`, c.month.transfer > 0 || c.month.cpu > 0 ? 'warn' : ''],
    ]);
    const from = c.first && c.first > c.month_start + 60000 ? `数え始めは ${fmtTime(c.first)}（それより前は月末までの見込みでならす）。` : '';
    $('ov-month-note').textContent = `${from}UTC の暦の月で区切る。料金は ${c.checked} に AWS の価格表で確かめた東京の値で、` +
      `1ドル ${YEN_PER_USD} 円で換算。無料プランのクレジットがある間は、実際の請求は 0 ドルのこともある。`;
  } catch (e) { ctx.onError(e); }
}

/// 通信量（A1）：7日間に終わった試合の、モードごとのまとめ
async function refreshTraffic(ctx, my) {
  try {
    const t = await getJson('/traffic?range=7d');
    if (my !== gen) return;
    renderTrafficStats($('ov-traffic'), t);
  } catch (e) { ctx.onError(e); }
}

async function refreshEvents(ctx, my) {
  try {
    const r = await getJson('/events?range=24h&limit=15');
    if (my !== gen) return;
    const tbody = $('ov-events');
    tbody.replaceChildren();
    if (!r.events.length) {
      tbody.appendChild(el('tr', {}, [el('td', { colspan: '4', class: 'muted', text: '24時間の出来事はありません。' })]));
      return;
    }
    for (const e of r.events) {
      tbody.appendChild(el('tr', { class: 'level-' + e.level }, [
        el('td', { text: fmtTime(e.ts) }),
        el('td', { text: LEVEL_NAMES[e.level] || String(e.level) }),
        el('td', { text: sourceName(e.source) }),
        el('td', { text: e.text, title: e.code }),
      ]));
    }
  } catch (e) { ctx.onError(e); }
}