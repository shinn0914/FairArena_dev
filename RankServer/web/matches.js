// 「試合」の画面（M3c）：今の試合・終わった試合・つながりの出来事を切り替えて出す。
// 今の試合は2秒ごとに /matches/live を読む。1試合1枚の札（試合が多いときは1試合1行の表）の「推移」を押すと、
// 下にその試合の1人ずつの推移のグラフを開く（開いている試合の分だけ /matches/live/{セッション} を読む）。
// 終わった試合とつながりの出来事は、範囲（1時間〜30日）を変えたときと30秒ごとに読み直す。終わった試合の行を押すと、下に詳しい中身を開く。
// 席ごとの検知（M4c）も出す（詳しくは「検知」の画面）。終わった試合のリプレイを落とし、開く命令をコピーできる（R4）。
import { api, getJson, AuthError, el, setFacts, fmtTime, fmtNum, fmtDuration, serviceName, MODE_NAMES, END_NAMES,
         OUTCOME_NAMES, SEAT_STATE_NAMES, PHASE_NAMES, CONN_NAMES, LIMITS, level, seatName, teamName, shortSession,
         detectCell } from './api.js';
import { LineChart, BarChart, toPoints } from './charts.js';
import { renderTraffic } from './traffic.js';
import { renderReplay } from './replay.js';

const $ = (id) => document.getElementById(id);
const CARD_MAX = 8;   // これより多い試合は、札ではなく1試合1行の表にする
const VIEWS = ['live', 'ended', 'conns'];
const RANGES = ['1h', '6h', '24h', '7d', '30d'];
const REWIND_LABELS = Array.from({ length: 16 }, (_, i) => (i < 15 ? String(i) : '15+'));

/// 今の試合の推移のグラフ（1人1本の線）
const LIVE_CHARTS = [
  { key: 'rtt_ms', title: 'RTT（ms、サーバーが測った）' },
  { key: 'jitter_ms', title: '揺れ（ms、クライアントの申告）' },
  { key: 'up_loss_pct', title: '上りのロス（%、サーバーが数えた）' },
  { key: 'down_loss_pct', title: '下りのロス（%、クライアントの申告）' },
  { key: 'atd_ms', title: 'ATD（ms、その人への配信の遅延）' },
  { key: 'fps', title: 'FPS（クライアントの申告。ボットは 0）' },
];

let wired = false;
let loopGen = 0;        // 読み直しの回数。画面や表示を切り替えたら、前の読み直しの返事を捨てる
let timers = [];
let ctxRef = null;
let view = 'live', range = '24h';
let lastLive = null, lastEnded = null;
let openLive = null;    // 推移を開いている今の試合のセッション
let liveCharts = [];
const liveViews = new Map();   // セッション → 作り置きの札か行（{ root, update }）
let liveMode = '';             // 'cards'・'table'（作り置きがどちらの形か）
let openEnded = null;   // 詳しい中身を開いている終わった試合の番号
let rewindChart = null;

/// 残しておく設定（見つからない・残せない所では既定のまま）
function load(key, def) { try { return localStorage.getItem(key) || def; } catch (e) { return def; } }
function save(key, value) { try { localStorage.setItem(key, value); } catch (e) { /* 残せない所でも動く */ } }

export function start(ctx) {
  ctxRef = ctx;
  view = VIEWS.includes(load('mt-view', 'live')) ? load('mt-view', 'live') : 'live';
  range = RANGES.includes(load('mt-range', '24h')) ? load('mt-range', '24h') : '24h';
  $('mt-hide-bots').checked = load('mt-hide-bots', '0') === '1';
  $('mt-mode').value = load('mt-mode', '');
  if (!wired) wire();
  show(view);
}

export function stop() {
  ++loopGen;
  timers.forEach(clearTimeout);
  timers = [];
  closeLive();
  closeEnded();
  clearLiveViews();
  $('mt-live-list').replaceChildren();
  lastLive = lastEnded = null;
}

function wire() {
  wired = true;
  $('mt-views').addEventListener('click', (e) => {
    const v = e.target.dataset && e.target.dataset.view;
    if (v && v !== view) show(v);
  });
  $('mt-ranges').addEventListener('click', (e) => {
    const r = e.target.dataset && e.target.dataset.range;
    if (!r || r === range) return;
    range = r;
    save('mt-range', r);
    closeEnded();
    show(view);
  });
  const rerender = () => {
    save('mt-mode', $('mt-mode').value);
    save('mt-server', $('mt-server').value);
    save('mt-hide-bots', $('mt-hide-bots').checked ? '1' : '0');
    if (view === 'live' && lastLive) renderLive();
    if (view === 'ended' && lastEnded) renderEnded();
  };
  for (const id of ['mt-mode', 'mt-server', 'mt-hide-bots']) $(id).addEventListener('change', rerender);
  $('mt-ld-close').addEventListener('click', () => { closeLive(); if (lastLive) renderLive(); });
  $('mt-ed-close').addEventListener('click', () => { closeEnded(); if (lastEnded) renderEnded(); });
}

/// 表示（今の試合・終わった試合・つながりの出来事）を切り替え、その表示の読み直しを始める
function show(v) {
  view = v;
  save('mt-view', v);
  for (const b of $('mt-views').querySelectorAll('button')) b.classList.toggle('active', b.dataset.view === v);
  for (const b of $('mt-ranges').querySelectorAll('button')) b.classList.toggle('active', b.dataset.range === range);
  $('mt-ranges').hidden = v === 'live';
  $('mt-mode-box').hidden = $('mt-server-box').hidden = $('mt-bots-box').hidden = v === 'conns';
  $('mt-live').hidden = v !== 'live';
  $('mt-ended').hidden = v !== 'ended';
  $('mt-conns').hidden = v !== 'conns';
  if (v !== 'live') closeLive();
  if (v !== 'ended') closeEnded();
  $('mt-note').textContent = '';

  ++loopGen;
  timers.forEach(clearTimeout);
  timers = [];
  if (v === 'live') repeat((my) => refreshLive(my), 2000);
  else if (v === 'ended') repeat((my) => refreshEnded(my), 30000);
  else repeat((my) => refreshConns(my), 30000);
}

/// f を今すぐ、その後 ms ごとに呼ぶ（表示を切り替えるか画面を閉じたら止まる）
function repeat(f, ms) {
  const my = loopGen;
  const tick = async () => {
    await f(my);
    if (my === loopGen) timers.push(setTimeout(tick, ms));
  };
  tick();
}

// ---- 絞り込み ----

const allBots = (seats) => seats.length > 0 && seats.every((s) => s.bot);

function filtered(list, seatsOf) {
  const mode = $('mt-mode').value, server = $('mt-server').value, hideBots = $('mt-hide-bots').checked;
  return list.filter((m) => (!mode || m.mode === mode) && (!server || String(m.port) === server) &&
    !(hideBots && allBots(seatsOf(m))));
}

/// ゲームサーバーの選びの中身を、見えている試合のポートに合わせる（選んでいたものは残す）
function updateServers(ports) {
  const sel = $('mt-server');
  const want = load('mt-server', sel.value);
  const list = Array.from(new Set(ports.map(String))).sort();
  if (want && !list.includes(want)) list.push(want);
  sel.replaceChildren(el('option', { value: '', text: '全部' }), ...list.map((p) => el('option', { value: p, text: p })));
  sel.value = want;
}

// ---- 今の試合 ----

async function refreshLive(my) {
  try {
    const r = await getJson('/matches/live');
    if (my !== loopGen) return;
    lastLive = r;
    renderLive();
    if (openLive) await refreshLiveDetail(my);
    ctxRef.onOk();
  } catch (e) { if (my === loopGen) ctxRef.onError(e); }
}

function renderLive() {
  const r = lastLive;
  updateServers(r.matches.map((m) => m.port));
  const list = filtered(r.matches, (m) => m.seats);
  let humans = 0, bots = 0;
  for (const m of list) for (const s of m.seats) { if (s.bot) ++bots; else ++humans; }
  $('mt-live-count').textContent = `${list.length} 試合・人 ${humans}・ボット ${bots}` +
    (list.length !== r.matches.length ? `（全部で ${r.matches.length} 試合）` : '');
  $('mt-note').textContent = r.full ? `同時に ${r.limits.matches} 試合を超えた分は出していません。` : '';

  const box = $('mt-live-list');
  if (!list.length) {
    clearLiveViews();
    box.replaceChildren(el('p', { class: 'note', text: r.matches.length ? '絞り込みに合う試合はありません。' : '今は試合がありません。' }));
    return;
  }
  // 札か1行ずつの表か。切り替わったときだけ、入れ物から作り直す
  const mode = list.length <= CARD_MAX ? 'cards' : 'table';
  if (mode !== liveMode) {
    clearLiveViews();
    liveMode = mode;
    box.replaceChildren(mode === 'cards' ? el('div', { class: 'matches' }) : liveTableShell());
  }
  // 札と行は試合ごとに作り置き、中の数字だけを書き換える（2秒ごとに作り直すと、押している途中のボタンやフォーカスが消える）
  const parent = mode === 'cards' ? box.firstChild : box.querySelector('tbody');
  const keep = new Set();
  list.forEach((m, i) => {
    let v = liveViews.get(m.session);
    if (!v) {
      v = mode === 'cards' ? makeCard(m) : makeRow(m);
      liveViews.set(m.session, v);
    }
    v.update(m, r.now);
    keep.add(m.session);
    if (parent.children[i] !== v.root) parent.insertBefore(v.root, parent.children[i] || null);
  });
  for (const [sid, v] of liveViews) {
    if (keep.has(sid)) continue;
    v.root.remove();
    liveViews.delete(sid);
  }
}

/// 作り置きの札と行を捨てる
function clearLiveViews() {
  liveViews.clear();
  liveMode = '';
}

/// 欄の中身を変える（文字・色・説明）
function setCell(node, text, cls = '', title = '') {
  node.textContent = text;
  node.className = cls;
  if (title) node.title = title;
  else node.removeAttribute('title');
}

const matchTitle = (m) => `${MODE_NAMES[m.mode] || m.mode}・${m.map}`;

/// 推移を開く・閉じるボタン（文字は update で変える）
function seriesButton(session) {
  const b = el('button', { type: 'button', class: 'quiet' });
  b.addEventListener('click', () => {
    if (openLive === session) closeLive();
    else openLiveDetail(session);
    renderLive();
  });
  return b;
}

const headRow = (names) => el('thead', {}, [el('tr', {}, names.map((h) => el('th', { text: h })))]);

/// 1試合の札（試合が CARD_MAX 以下のとき）
function makeCard(m) {
  const title = el('strong'), place = el('span', { class: 'muted' }), info = el('div');
  const tbody = el('tbody');
  const seats = m.seats.map(() => {
    const tds = Array.from({ length: 11 }, () => el('td'));
    const tr = el('tr', {}, tds);
    tbody.appendChild(tr);
    return { tr, tds };
  });
  const button = seriesButton(m.session);
  const root = el('div', { class: 'match' }, [
    el('div', { class: 'match-head' }, [title, place]),
    info,
    el('div', { class: 'table' }, [el('table', {}, [headRow(['席', 'チーム', '状態', 'RTT', 'ロス 上/下', '揺れ', 'FPS', 'ATD', '倒/倒され', '経路', '検知']), tbody])]),
    button,
  ]);
  return {
    root,
    update(m, now) {
      root.className = 'match' + (openLive === m.session ? ' open' : '');
      title.textContent = matchTitle(m);
      setCell(place, `${serviceName('gameserver', m.port)}・試合 ${shortSession(m.session)}`, 'muted', m.session);
      setCell(info, `${PHASE_NAMES[m.phase] || m.phase}・ラウンド ${m.round}・得点 ${m.team_rounds.join('-')}・` +
        `経過 ${fmtDuration((now - m.started) / 1000)}・残り ${m.round_remain_s}秒`, m.phase === 'paused' ? 'warn' : 'muted');
      m.seats.forEach((s, i) => {
        if (!seats[i]) return;
        const { tr, tds } = seats[i];
        const c = s.client;
        tr.className = s.state;
        setCell(tds[0], seatName(s.seat, s.bot));
        setCell(tds[1], teamName(s.team));
        setCell(tds[2], SEAT_STATE_NAMES[s.state] || s.state);
        setCell(tds[3], s.state === 'playing' ? String(s.rtt_ms) : '-', level(s.rtt_ms, LIMITS.pingWarn, LIMITS.pingCrit),
          `サーバーが測った ${s.rtt_ms}ms（ばらつき ${s.rtt_var_ms}ms）` + (c ? `・クライアントが測った ${c.rtt_ms}ms` : ''));
        setCell(tds[4], `${fmtNum(s.up_loss_pct, 1)} / ${c ? fmtNum(c.down_loss_pct, 1) : '-'}`,
          level(Math.max(s.up_loss_pct, c ? c.down_loss_pct : 0), LIMITS.lossWarn, LIMITS.lossCrit));
        setCell(tds[5], c ? fmtNum(c.jitter_ms, 1) : '-');
        setCell(tds[6], c && !s.bot ? fmtNum(c.fps) : '-', c && !s.bot ? level(c.fps, LIMITS.fpsWarn, LIMITS.fpsCrit, true) : '');
        setCell(tds[7], String(s.atd_ms));
        setCell(tds[8], `${s.kills} / ${s.deaths}`);
        setCell(tds[9], s.relay ? '中継' : 'UDP');
        const dc = detectCell(s.detect);
        setCell(tds[10], dc.text, dc.cls, dc.title);        
      });
      button.textContent = openLive === m.session ? '推移を閉じる' : '推移を見る';
    },
  };
}

/// 試合が多いときの、1試合1行の表の入れ物
function liveTableShell() {
  return el('div', { class: 'table' }, [el('table', {}, [
    headRow(['試合', 'ゲームサーバー', '進み', '経過', '人・ボット', '最大 RTT', '最大ロス（%）', '切れている', '検知（線）', '']),
    el('tbody'),
  ])]);
}

/// 1試合1行
function makeRow(m) {
  const tds = Array.from({ length: 9 }, () => el('td'));
  const button = seriesButton(m.session);
  const root = el('tr', {}, [...tds, el('td', {}, [button])]);
  return {
    root,
    update(m, now) {
      const playing = m.seats.filter((s) => s.state === 'playing');
      const maxRtt = Math.max(0, ...playing.map((s) => s.rtt_ms));
      const maxLoss = Math.max(0, ...m.seats.map((s) => Math.max(s.up_loss_pct, s.client ? s.client.down_loss_pct : 0)));
      const away = m.seats.length - playing.length;
      const bots = m.seats.filter((s) => s.bot).length;
      root.className = openLive === m.session ? 'open' : '';
      setCell(tds[0], matchTitle(m));
      setCell(tds[1], serviceName('gameserver', m.port));
      setCell(tds[2], `${PHASE_NAMES[m.phase] || m.phase}・ラウンド ${m.round}・${m.team_rounds.join('-')}`);
      setCell(tds[3], fmtDuration((now - m.started) / 1000));
      setCell(tds[4], `人 ${m.seats.length - bots}・ボット ${bots}`);
      setCell(tds[5], String(maxRtt), level(maxRtt, LIMITS.pingWarn, LIMITS.pingCrit));
      setCell(tds[6], fmtNum(maxLoss, 1), level(maxLoss, LIMITS.lossWarn, LIMITS.lossCrit));
      setCell(tds[7], away ? `${away} 人` : '-', away ? 'warn' : '');
      const lined = m.seats.filter((s) => s.detect && s.detect.line).length;
      setCell(tds[8], lined ? `${lined} 人` : '-', lined ? 'alert' : '');      
      button.textContent = openLive === m.session ? '推移を閉じる' : '推移を見る';
    },
  };
}

function openLiveDetail(session) {
  closeLive();
  openLive = session;
  $('mt-live-detail').hidden = false;
  $('mt-ld-title').textContent = '推移を読んでいます';
  $('mt-ld-note').textContent = '';
  const my = loopGen;
  refreshLiveDetail(my)
    .then(() => $('mt-live-detail').scrollIntoView({ behavior: 'smooth', block: 'nearest' }))
    .catch((e) => ctxRef.onError(e));
}

function closeLive() {
  openLive = null;
  liveCharts.forEach((c) => c.destroy());
  liveCharts = [];
  $('mt-ld-charts').replaceChildren();
  $('mt-live-detail').hidden = true;
}

async function refreshLiveDetail(my) {
  const session = openLive;
  const r = await api('/matches/live/' + session);
  if (my !== loopGen || session !== openLive) return;
  if (r.status === 401) throw new AuthError('ログインが切れました');
  if (r.status === 404) {
    closeLive();
    $('mt-note').textContent = '推移を開いていた試合は終わりました。「終わった試合」で中身を見られます。';
    if (lastLive) renderLive();
    return;
  }
  if (r.status !== 200 || !r.body) throw new Error(`/matches/live/${session} が ${r.status} を返しました`);
  const m = r.body.match, s = r.body.series;
  $('mt-ld-title').textContent = `${matchTitle(m)}・${serviceName('gameserver', m.port)} の推移（試合 ${shortSession(m.session)}）`;
  if (!m.history) {
    const max = lastLive ? lastLive.limits.history : 64;
    $('mt-ld-note').textContent = `この試合は推移を持っていません（推移を持つのは、同時に ${max} 試合まで）。`;
    return;
  }
  $('mt-ld-note').textContent = '1人1本の線。切れていた間と、申告が届かなかった秒は線を切ります。';
  if (!liveCharts.length) {
    const box = $('mt-ld-charts');
    for (const def of LIVE_CHARTS) {
      const canvas = el('canvas');
      box.appendChild(el('div', {}, [el('h3', { text: def.title }), el('div', { class: 'chart' }, [canvas])]));
      liveCharts.push(new LineChart(canvas, m.seats.map((x) => ({ label: seatName(x.seat, x.bot) }))));
    }
  }
  LIVE_CHARTS.forEach((def, k) => {
    liveCharts[k].set(s.seats.map((seat) => toPoints(s.t, seat[def.key], 1000)));
  });
}

// ---- 終わった試合 ----

async function refreshEnded(my) {
  try {
    const r = await getJson(`/matches?range=${range}&limit=500`);
    if (my !== loopGen) return;
    lastEnded = r;
    renderEnded();
    ctxRef.onOk();
  } catch (e) { if (my === loopGen) ctxRef.onError(e); }
}

function winnerText(w) {
  if (w === null || w === undefined) return '決まらず';
  if (w === 'draw') return '引き分け';
  return teamName(w);
}

function renderEnded() {
  const r = lastEnded;
  updateServers(r.matches.map((m) => m.port));
  const list = filtered(r.matches, (m) => m.players);
  $('mt-ended-count').textContent = `${list.length} 試合` + (list.length !== r.matches.length ? `（全部で ${r.matches.length} 試合）` : '') +
    (r.matches.length >= 500 ? '・新しい 500 試合まで' : '');
  const tbody = $('mt-ended-rows');
  tbody.replaceChildren();
  if (!list.length) {
    tbody.appendChild(el('tr', {}, [el('td', { colspan: '11', class: 'muted',
      text: r.matches.length ? '絞り込みに合う試合はありません。' : 'この範囲に終わった試合はありません。' })]));
    return;
  }
  for (const m of list) {
    const humans = m.players.filter((p) => !p.bot);
    const rtt = humans.length ? humans.reduce((a, p) => a + p.rtt_avg_ms, 0) / humans.length : null;
    const lined = m.players.filter((p) => p.detect && p.detect.line).length;    
    const tr = el('tr', { class: 'clickable' + (openEnded === m.id ? ' open' : '') }, [
      el('td', { text: fmtTime(m.ended) }),
      el('td', { text: MODE_NAMES[m.mode] || m.mode }),
      el('td', { text: m.map }),
      el('td', { text: fmtDuration(m.duration_s) }),
      el('td', { text: m.team_rounds.join('-') }),
      el('td', { text: winnerText(m.winner_team) }),
      el('td', { text: END_NAMES[m.end_reason] || m.end_reason, class: m.end_reason === 'score' ? '' : 'warn' }),
      el('td', { text: `人 ${humans.length}・ボット ${m.players.length - humans.length}` }),
      el('td', { text: rtt === null ? '-' : `${fmtNum(rtt)} ms`, class: level(rtt, LIMITS.pingWarn, LIMITS.pingCrit) }),
      el('td', { text: String(m.port) }),
      el('td', { text: lined ? `${lined} 人` : '-', class: lined ? 'alert' : '' }),      
    ]);
    tr.addEventListener('click', () => openEndedDetail(m.id));
    tbody.appendChild(tr);
  }
}

async function openEndedDetail(id) {
  closeEnded();
  openEnded = id;
  if (lastEnded) renderEnded();
  const my = loopGen;
  try {
    const m = await getJson('/matches/' + id);
    if (my !== loopGen || openEnded !== id) return;
    renderEndedDetail(m);
    $('mt-ended-detail').hidden = false;
    $('mt-ended-detail').scrollIntoView({ behavior: 'smooth', block: 'nearest' });
  } catch (e) { ctxRef.onError(e); }
}

function closeEnded() {
  openEnded = null;
  if (rewindChart) rewindChart.destroy();
  rewindChart = null;
  $('mt-ended-detail').hidden = true;
}

/// つながりの出来事の長さの書き方
function connValue(c) {
  switch (c.kind) {
    case 'drop': return `猶予 ${fmtDuration(c.value_ms / 1000)}`;
    case 'back': return `${fmtNum(c.value_ms / 1000, 1)}秒切れていた`;
    case 'migrate': return `${fmtNum(c.value_ms)}ms 止まった`;
    default: return '-';
  }
}

/// つながりの出来事の名前（外れたのが検知で外したため・自分で抜けたためなら、そう書く。M4e・版7）
const connName = (c) => (c.kicked ? '検知で外した' : c.left ? '自分で抜けた' : (CONN_NAMES[c.kind] || c.kind));

function connMarks(c) {
  return [c.paused ? '試合を止めた' : '', c.ip_changed ? 'IP も変わった' : '', c.relay ? '443番の中継' : '',
          c.quick ? 'サーバーが気づく前に戻った' : '', c.until_end ? '席は試合の終わりまで' : ''].filter(Boolean).join('・');
}

/// 検知の欄（文字・色・種類ごとの回数の説明）
function detectTd(d) {
  const c = detectCell(d);
  return el('td', { text: c.text, class: c.cls, title: c.title });
}

function renderEndedDetail(m) {
  const bot = (seat) => { const p = m.players.find((x) => x.seat === seat); return p ? p.bot : false; };
  $('mt-ed-title').textContent = `${MODE_NAMES[m.mode] || m.mode}・${m.map}（${fmtTime(m.started)} から）`;
  setFacts($('mt-ed-facts'), [
    ['長さ', fmtDuration(m.duration_s)], ['得点', m.team_rounds.join('-')], ['勝ち', winnerText(m.winner_team)],
    ['終わり方', END_NAMES[m.end_reason] || m.end_reason], ['ATD', m.atd_on ? 'あり' : 'なし（計測）'],
    ['ゲームサーバー', String(m.port)], ['試合', m.session],
  ]);
  renderReplay($('mt-ed-replay'), m.id, m.replay, ctxRef);   // R4  

  const tbody = $('mt-ed-players');
  tbody.replaceChildren();
  for (const p of m.players) {
    const v = p.view, g = p.guess;
    const conn = `${p.drops}・${p.reconnects}・${p.migrations}` + (p.stall_max_ms > 0 ? `（止まり最大 ${p.stall_max_ms}ms）` : '');
    tbody.appendChild(el('tr', { class: p.outcome === 'played' ? '' : 'dropped' }, [
      el('td', { text: seatName(p.seat, p.bot) }),
      el('td', { text: teamName(p.team) }),
      el('td', { text: OUTCOME_NAMES[p.outcome] || p.outcome }),
      el('td', { text: `${p.kills} / ${p.deaths}` }),
      el('td', { text: `${fmtNum(p.rtt_avg_ms)} / ${fmtNum(p.rtt_max_ms)} ms`, class: level(p.rtt_avg_ms, LIMITS.pingWarn, LIMITS.pingCrit) }),
      el('td', { text: `${fmtNum(p.up_loss_pct, 1)} / ${p.down_loss_pct === null ? '-' : fmtNum(p.down_loss_pct, 1)} %` }),
      el('td', { text: p.jitter_ms === null ? '-' : `${fmtNum(p.jitter_ms, 1)} ms` }),
      el('td', { text: p.bot || p.fps_avg === null ? '-' : `${fmtNum(p.fps_avg)} / ${fmtNum(p.fps_min)}`,
                 class: p.bot || p.fps_min === null ? '' : level(p.fps_min, LIMITS.fpsWarn, LIMITS.fpsCrit, true) }),
      el('td', { text: `+${fmtNum(p.atd.atd_avg_ms)}ms（交戦 ${fmtDuration(p.atd.engaged_ticks / 60)}）` }),
      el('td', { text: conn, class: p.drops || p.migrations ? 'warn' : '' }),
      el('td', { text: `${v.shots}・${v.declared}・${v.clamped}` }),
      el('td', { text: v.declared ? `${fmtNum(v.diff_avg_ticks, 2)} / ${fmtNum(v.abs_avg_ticks, 2)} tick` : '申告なし' }),
      el('td', { text: `${g.guesses} 回・${g.judged ? fmtNum(g.aim_err_deg, 2) + '°' : '-'}` }),
      detectTd(p.detect),      
    ]));
  }

  const pairs = $('mt-ed-pairs');
  pairs.replaceChildren();
  if (!m.pairs.length) pairs.appendChild(el('tr', {}, [el('td', { colspan: '4', class: 'muted', text: '交戦した組はありません。' })]));
  for (const r of m.pairs) {
    pairs.appendChild(el('tr', {}, [
      el('td', { text: `${seatName(r.a, bot(r.a))}–${seatName(r.b, bot(r.b))}` }),
      el('td', { text: fmtDuration(r.ticks / 60) }),
      el('td', { text: `${fmtNum(r.raw_diff_ms, 1)} ms` }),
      el('td', { text: `${fmtNum(r.eff_diff_ms, 1)} ms`, class: r.eff_diff_ms < r.raw_diff_ms ? 'ok' : '' }),
    ]));
  }

  if (rewindChart) rewindChart.destroy();
  rewindChart = new BarChart($('mt-ed-rewind'), REWIND_LABELS, m.players.map((p) => ({ label: seatName(p.seat, p.bot) })), { unit: '' });
  rewindChart.set(m.players.map((p) => p.view.rewind));

  const conns = $('mt-ed-conns');
  conns.replaceChildren();
  if (!m.connections.length) conns.appendChild(el('tr', {}, [el('td', { colspan: '5', class: 'muted', text: '接続が切れた・再接続・引っ越しはありませんでした。' })]));
  for (const c of m.connections) {
    conns.appendChild(el('tr', {}, [
      el('td', { text: fmtTime(c.ts) }),
      el('td', { text: seatName(c.seat, bot(c.seat)) }),
      el('td', { text: connName(c) }),
      el('td', { text: connValue(c) }),
      el('td', { text: connMarks(c) }),
    ]));
  }
  
   renderTraffic($('mt-ed-traffic'), m);   // 通信量（A1） 
}

// ---- つながりの出来事 ----

async function refreshConns(my) {
  try {
    const r = await getJson(`/connections?range=${range}&limit=300`);
    if (my !== loopGen) return;
    const s = r.stats;
    setFacts($('mt-conn-stats'), [
      ['接続が切れた', `${s.drops} 回（試合を止めた ${s.drops_paused}）`],
      ['再接続で戻った', `${s.backs} 回（中央値 ${fmtNum(s.back_p50_ms / 1000, 1)}秒・最長 ${fmtNum(s.back_max_ms / 1000, 1)}秒）`],
      ['猶予切れで外れた', `${s.outs} 回`, s.outs ? 'warn' : ''],
      ['引っ越し', `${s.migrations} 回（IP も変わった ${s.ip_changed}・止まった中央値 ${fmtNum(s.stall_p50_ms)}ms・最長 ${fmtNum(s.stall_max_ms)}ms）`],
      ['中継の席', `${s.relay_seats} / ${s.seats} 席（範囲の中に終わった試合）`],
    ]);
    const tbody = $('mt-conn-rows');
    tbody.replaceChildren();
    if (!r.events.length) tbody.appendChild(el('tr', {}, [el('td', { colspan: '7', class: 'muted', text: 'この範囲につながりの出来事はありません。' })]));
    for (const c of r.events) {
      tbody.appendChild(el('tr', { class: c.kicked ? 'level-2' : c.kind === 'out' ? 'level-1' : '' }, [
        el('td', { text: fmtTime(c.ts) }),
        el('td', { text: serviceName('gameserver', c.port) }),
        el('td', { text: shortSession(c.session), title: c.session }),
        el('td', { text: `席${c.seat + 1}` }),
        el('td', { text: connName(c) }),
        el('td', { text: connValue(c) }),
        el('td', { text: connMarks(c) }),
      ]));
    }
    ctxRef.onOk();
  } catch (e) { if (my === loopGen) ctxRef.onError(e); }
}