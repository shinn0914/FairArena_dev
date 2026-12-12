// 「検知」の画面（M4c）：範囲（1時間〜30日）の中に終わった試合の、種類ごとのまとめ（人とボットを分ける）と、
// 検知の一覧（/detections）。一覧の行を押すと、その人の記録と、今の試合なら線までの近さ、終わった試合なら終わりの数を
// 開く（/detections/{セッション}/{席}）。一覧は範囲を変えたときと30秒ごと、開いた人が試合中の間は3秒ごとに読み直す。
// 終わった試合なら、リプレイを落として、その人に見えていたものを確かめられる（R4）。
import { api, getJson, AuthError, el, setFacts, fmtTime, fmtNum, serviceName, seatName, shortSession,
         DETECT_KINDS, DETECT_NAMES, DETECT_SHORT, DETECT_STAGES, STAGE_NAMES, DETECT_LINES, DETECT_MODE_NAMES } from './api.js';
import { renderReplay } from './replay.js';

const $ = (id) => document.getElementById(id);
const RANGES = ['1h', '6h', '24h', '7d', '30d'];
const LIMIT = 500;   // 一覧に読む数（新しい順）

let wired = false;
let loopGen = 0;        // 一覧の読み直しの回数。範囲を変えたり画面を閉じたりしたら、前の返事を捨てる
let timers = [];
let ctxRef = null;
let range = '24h';
let last = null;        // /detections の返事
let open = null;        // 開いている人（{ session, seat }）
let detailGen = 0;      // 開いている人の読み直しの回数
let detailTimer = null;

function load(key, def) { try { return localStorage.getItem(key) || def; } catch (e) { return def; } }
function save(key, value) { try { localStorage.setItem(key, value); } catch (e) { /* 残せない所でも動く */ } }

export function start(ctx) {
  ctxRef = ctx;
  range = RANGES.includes(load('dt-range', '24h')) ? load('dt-range', '24h') : '24h';
  if (!wired) wire();
  $('dt-kind').value = load('dt-kind', '');
  $('dt-hide-bots').checked = load('dt-hide-bots', '0') === '1';
  begin();
}

export function stop() {
  ++loopGen;
  timers.forEach(clearTimeout);
  timers = [];
  closeDetail();
  last = null;
}

function wire() {
  wired = true;
  $('dt-kind').replaceChildren(el('option', { value: '', text: '全部' }),
    ...DETECT_KINDS.map((k) => el('option', { value: k, text: DETECT_NAMES[k] })));
  $('dt-ranges').addEventListener('click', (e) => {
    const r = e.target.dataset && e.target.dataset.range;
    if (!r || r === range) return;
    range = r;
    save('dt-range', r);
    begin();
  });
  const rerender = () => {
    save('dt-kind', $('dt-kind').value);
    save('dt-hide-bots', $('dt-hide-bots').checked ? '1' : '0');
    if (last) renderList();
  };
  $('dt-kind').addEventListener('change', rerender);
  $('dt-hide-bots').addEventListener('change', rerender);
  $('dt-d-close').addEventListener('click', () => { closeDetail(); if (last) renderList(); });
}

/// 一覧の読み直しを始め直す（画面を開いたときと、範囲を変えたとき）
function begin() {
  for (const b of $('dt-ranges').querySelectorAll('button')) b.classList.toggle('active', b.dataset.range === range);
  const my = ++loopGen;
  timers.forEach(clearTimeout);
  timers = [];
  const tick = async () => {
    await refresh(my);
    if (my === loopGen) timers.push(setTimeout(tick, 30000));
  };
  tick();
}

async function refresh(my) {
  try {
    const r = await getJson(`/detections?range=${range}&limit=${LIMIT}`);
    if (my !== loopGen) return;
    last = r;
    renderStats();
    renderList();
    ctxRef.onOk();
  } catch (e) { if (my === loopGen) ctxRef.onError(e); }
}

/// 数字の札1枚
function kpi(label, value, sub, cls = '') {
  return el('div', { class: 'kpi' }, [
    el('div', { class: 'label', text: label }),
    el('div', { class: 'value ' + cls, text: value }),
    el('div', { class: 'sub', text: sub }),
  ]);
}

/// 外す線を越えた席の数（1席は1つの種類でしか越えない）
const lineSeats = (side) => side.kinds.reduce((a, k) => a + k.lines, 0);

function renderStats() {
  const s = last.stats, h = s.humans, b = s.bots;
  const hl = lineSeats(h), bl = lineSeats(b);
  $('dt-note').textContent = s.matches
    ? `範囲の中に終わった ${s.matches} 試合のうち、検知を数えていた席（人 ${h.seats}・ボット ${b.seats}）から数えています。試合中の分は、終わってから入ります。`
    : 'この範囲に終わった試合はありません。';
  $('dt-kpis').replaceChildren(
    kpi('外す線を越えた人の席', `${hl} 席`, h.seats ? `数えた ${h.seats} 席のうち ${fmtNum(hl * 100 / h.seats, 1)}%` : '数えた人の席がありません',
      hl ? 'alert' : h.seats ? 'ok' : ''),
    kpi('外す線を越えたボットの席', `${bl} 席`, b.seats ? `数えた ${b.seats} 席のうち` : '数えたボットの席がありません', bl ? 'warn' : ''),
    kpi('いちばん速かった窓（人）', h.speed_max === null ? '-' : `${fmtNum(h.speed_max, 3)} 倍`, '時間の改造を見る窓の速さ（1 が正常）'),
    kpi('窓の中の古い申告（人の最大）', `${h.old_view_max} 回`, '1秒の中はまとめて1回と数える'),
  );

  const tbody = $('dt-kinds');
  tbody.replaceChildren();
  h.kinds.forEach((k, i) => {
    const bk = b.kinds[i];
    tbody.appendChild(el('tr', { class: k.lines ? 'level-2' : (k.seats && k.stage < 3 ? 'level-1' : '') }, [
      el('td', { text: DETECT_NAMES[k.kind] || k.kind, title: k.kind }),
      el('td', { text: STAGE_NAMES[k.stage] || String(k.stage) }),
      el('td', { text: `${k.seats} 席` }),
      el('td', { text: String(k.count) }),
      el('td', { text: `${k.lines} 席`, class: k.lines ? 'alert' : '' }),
      el('td', { text: `${bk.seats} 席` }),
      el('td', { text: String(bk.count) }),
      el('td', { text: `${bk.lines} 席`, class: bk.lines ? 'warn' : '' }),
      el('td', { text: DETECT_LINES[k.kind] || '-' }),
    ]));
  });
}

function renderList() {
  const kind = $('dt-kind').value, hideBots = $('dt-hide-bots').checked;
  const all = last.detections;
  const list = all.filter((d) => (!kind || d.kind === kind) && !(hideBots && d.bot));
  $('dt-count').textContent = `${list.length} 件` + (list.length !== all.length ? `（全部で ${all.length} 件）` : '') +
    (all.length >= LIMIT ? `・新しい ${LIMIT} 件まで` : '');
  const tbody = $('dt-rows');
  tbody.replaceChildren();
  if (!list.length) {
    tbody.appendChild(el('tr', {}, [el('td', { colspan: '8', class: 'muted',
      text: all.length ? '絞り込みに合う検知はありません。' : 'この範囲に検知はありません。' })]));
    return;
  }
  for (const d of list) {
    const isOpen = open && open.session === d.session && open.seat === d.seat;
    const tr = el('tr', { class: 'clickable' + (d.line ? ' level-2' : '') + (isOpen ? ' open' : '') }, [
      el('td', { text: fmtTime(d.ts) }),
      el('td', { text: serviceName('gameserver', d.port) }),
      el('td', { text: shortSession(d.session), title: d.session + (d.match ? `（終わった試合 ${d.match}）` : '（まだ終わっていない試合）') }),
      el('td', { text: seatName(d.seat, d.bot) + (d.relay ? '・中継' : '') }),
      el('td', { text: DETECT_NAMES[d.kind] || d.kind, title: d.kind }),
      el('td', { text: d.line ? `${d.count} 回目・線を越えた` : `${d.count} 回目`, class: d.line ? 'alert' : '' }),
      el('td', { text: d.kicked ? '外した' : (DETECT_MODE_NAMES[d.mode] || d.mode) }),
      el('td', { text: d.detail }),
    ]);
    tr.addEventListener('click', () => openDetail(d.session, d.seat));
    tbody.appendChild(tr);
  }
}

// ---- 1人の詳しい中身 ----

function openDetail(session, seat) {
  closeDetail();
  open = { session, seat };
  if (last) renderList();
  $('dt-detail').hidden = false;
  $('dt-d-title').textContent = '読んでいます';
  const my = ++detailGen;
  let first = true;
  const tick = async () => {
    const again = await refreshDetail(my);
    if (my !== detailGen) return;
    if (first) { first = false; $('dt-detail').scrollIntoView({ behavior: 'smooth', block: 'nearest' }); }
    if (again) detailTimer = setTimeout(tick, 3000);
  };
  tick();
}

function closeDetail() {
  ++detailGen;
  clearTimeout(detailTimer);
  detailTimer = null;
  open = null;
  $('dt-detail').hidden = true;
}

/// 開いている人を読む。読み直しを続けるなら true（試合中か、読めなかったとき）
async function refreshDetail(my) {
  const o = open;
  try {
    const r = await api(`/detections/${o.session}/${o.seat}`);
    if (my !== detailGen) return false;
    if (r.status === 401) throw new AuthError('ログインが切れました');
    if (r.status === 404) {
      $('dt-d-title').textContent = 'この人の記録は見つかりませんでした（30日より古い試合は消えています）。';
      return false;
    }
    if (r.status !== 200 || !r.body) throw new Error(`/detections/${o.session}/${o.seat} が ${r.status} を返しました`);
    renderDetail(r.body);
    ctxRef.onOk();
    return r.body.live !== null;
  } catch (e) {
    if (my === detailGen) ctxRef.onError(e);
    return true;
  }
}

/// 線までの近さの1行（名前・棒・文）
function meter(label, value, max, text) {
  return [
    el('span', { class: 'muted', text: label }),
    el('progress', { max: String(max), value: String(Math.min(value, max)), class: value >= max ? 'full' : '' }),
    el('span', { text }),
  ];
}

function renderDetail(j) {
  const live = j.live, match = j.match, recs = j.detections;
  const bot = match ? match.bot : (recs.length ? recs[0].bot : false);
  const port = live ? live.port : (recs.length ? recs[0].port : null);
  const d = live ? live.detect : (match ? match.detect : null);
  $('dt-d-title').textContent = `${seatName(j.seat, bot)}・試合 ${shortSession(j.session)}` +
    (live ? '（試合中）' : match ? '（終わった試合）' : '');

  setFacts($('dt-d-facts'), [
    ['試合', j.session],
    ['ゲームサーバー', port === null ? '-' : String(port)],
    ['状態', live ? '試合中（3秒ごとに読み直す）' : match ? `終わった試合（番号 ${match.id}）` : '要約が届いていない試合'],
    ['外す線', d ? (d.line ? `越えた（${DETECT_NAMES[d.line] || d.line}）` : '越えていない') : '数えていない', d && d.line ? 'alert' : ''],
    ['いちばん速かった窓', d && d.speed_max !== null ? `${fmtNum(d.speed_max, 3)} 倍` : '-'],
    ['窓の中の古い申告の最大', d ? `${d.old_view_max} 回` : '-'],
  ]);

  // 終わった試合のリプレイ（R4）。試合中はまだ書いていない（終わってから書く）ので出さない
  const showReplay = !!match && !live;
  $('dt-d-replay-box').hidden = !showReplay;
  if (showReplay) renderReplay($('dt-d-replay'), match.id, match.replay, ctxRef);

  // 線までの近さ（試合中だけ。線の数はゲームサーバーが送ってくる）
  const box = $('dt-d-meters');
  box.replaceChildren();
  const rules = live ? live.rules : null;
  if (rules && d) {
    box.append(
      ...meter('時間の改造', d.speed_strikes, rules.speed_strike_limit,
        `速い窓が ${d.speed_strikes} 回続いた（線は ${rules.speed_strike_limit} 回。${fmtNum(rules.speed_limit, 2)} 倍を超えた窓を数える・今の窓 ` +
        `${d.speed_last === null ? '-' : fmtNum(d.speed_last, 3) + ' 倍'}）`),
      ...meter('古い tick の申告', d.old_view_in_window, rules.old_view_limit,
        `${rules.old_view_window_s}秒の窓の中で ${d.old_view_in_window} 回（線は ${rules.old_view_limit} 回）`),
    );
  }

  // 種類ごとの回数は横に1行（見出しは短い名前、元の名前と段は title）
  $('dt-d-kinds').replaceChildren(el('tr', {}, DETECT_KINDS.map((k) =>
    el('th', { text: DETECT_SHORT[k], title: `${DETECT_NAMES[k]}（${STAGE_NAMES[DETECT_STAGES[k]]}）` }))));
  const counts = $('dt-d-counts');
  counts.replaceChildren();
  if (!d) counts.appendChild(el('tr', {}, [el('td', { colspan: String(DETECT_KINDS.length), class: 'muted', text: 'この席は検知を数えていませんでした。' })]));
  else {
    counts.appendChild(el('tr', {}, DETECT_KINDS.map((k) => {
      const n = d.counts[k] || 0;
      return el('td', { text: String(n), class: d.line === k ? 'alert' : (n && k !== 'stuffing' ? 'warn' : '') });
    })));
  }

  const rows = $('dt-d-rows');
  rows.replaceChildren();
  if (!recs.length) rows.appendChild(el('tr', {}, [el('td', { colspan: '4', class: 'muted', text: '記録はありません。' })]));
  for (const r of recs) {
    rows.appendChild(el('tr', { class: r.line ? 'level-2' : '' }, [
      el('td', { text: fmtTime(r.ts) }),
      el('td', { text: DETECT_NAMES[r.kind] || r.kind }),
      el('td', { text: r.line ? `${r.count} 回目・線を越えた` : `${r.count} 回目`, class: r.line ? 'alert' : '' }),
      el('td', { text: r.detail }),
    ]));
  }
}
