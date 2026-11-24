// 試合の通信量（A1）：終わった試合の詳しい中身に出す表と積み上げの棒（席を切り替える）と、概要に出すモードごとのまとめ。
// 大きさは4つの段（中身・暗号化の後・ENet の頭込み・回線を流れる大きさ）。後ろの2つは見積もり（ENet の頭 約10B、IP と UDP の頭 28B）。
// 上りは、サーバーが実際に数えた「届いた UDP」も並べる（見積もりとの差は、ENet の確認の返事・ping と、1つの UDP に複数入った分）。
import { el, fmtNum, fmtBytes, trafficKindName, seatName, MODE_NAMES } from './api.js';

const DIRS = [['up', '上り（クライアント → サーバー）'], ['down', '下り（サーバー → クライアント）']];
const LAYERS = ['count', 'plain', 'sealed', 'enet', 'wire'];
const BAR_KINDS = 4;   // 棒で色を分ける種類の数（ほかは「その他」にまとめる）

/// 4つの段を足す
function addLayers(a, b) {
  for (const k of LAYERS) a[k] = (a[k] || 0) + (b[k] || 0);
  return a;
}

/// 全員の分を足し合わせる（種類ごと・向きごと）
function mergeSeats(seats) {
  const out = { udp_in: { count: 0, bytes: 0, wire: 0 }, up: { kinds: [], total: {} }, down: { kinds: [], total: {} } };
  for (const s of seats) {
    for (const k of ['count', 'bytes', 'wire']) out.udp_in[k] += s.udp_in[k];
    for (const [d] of DIRS) {
      addLayers(out[d].total, s[d].total);
      for (const one of s[d].kinds) {
        let row = out[d].kinds.find((x) => x.kind === one.kind);
        if (!row) { row = { kind: one.kind }; out[d].kinds.push(row); }
        addLayers(row, one);
      }
    }
  }
  for (const [d] of DIRS) out[d].kinds.sort((a, b) => a.kind - b.kind);
  return out;
}

/// 積み上げの棒（回線を流れる大きさの割合）と、その色の見方
function shareBar(kinds, total) {
  const sorted = [...kinds].sort((a, b) => b.wire - a.wire);
  const parts = sorted.slice(0, BAR_KINDS).map((k) => ({ name: trafficKindName(k.kind), wire: k.wire }));
  const rest = sorted.slice(BAR_KINDS).reduce((a, k) => a + k.wire, 0);
  if (rest > 0) parts.push({ name: 'その他', wire: rest });
  const bar = el('div', { class: 'tbar', role: 'img' });
  const legend = el('div', { class: 'tlegend' });
  const label = [];
  parts.forEach((p, i) => {
    const pct = total > 0 ? (p.wire / total) * 100 : 0;
    const seg = el('span', { class: 'tseg tc' + (p.name === 'その他' ? 'x' : i) });
    seg.style.width = pct + '%';   // CSP は style 属性を止めるが、要素の style を JS で変えるのはかまわない
    bar.appendChild(seg);
    legend.appendChild(el('span', {}, [el('i', { class: 'tc' + (p.name === 'その他' ? 'x' : i) }),
      document.createTextNode(`${p.name} ${fmtNum(pct, 1)}%`)]));
    label.push(`${p.name} ${fmtNum(pct, 1)}%`);
  });
  bar.setAttribute('aria-label', label.join('、'));
  return [bar, legend];
}

/// 1つの向きの表
function dirTable(dir, durationS) {
  const perS = (b) => (durationS > 0 ? fmtBytes(b / durationS) + '/s' : '-');
  const tbody = el('tbody');
  for (const k of dir.kinds) {
    tbody.appendChild(el('tr', {}, [
      el('td', { text: trafficKindName(k.kind) }),
      el('td', { class: 'num', text: fmtNum(k.count) }),
      el('td', { class: 'num', text: k.count ? `${fmtNum(k.plain / k.count, 1)} B` : '-' }),
      el('td', { class: 'num', text: fmtBytes(k.plain) }),
      el('td', { class: 'num', text: fmtBytes(k.sealed) }),
      el('td', { class: 'num', text: fmtBytes(k.enet) }),
      el('td', { class: 'num', text: fmtBytes(k.wire) }),
      el('td', { class: 'num', text: perS(k.wire) }),
    ]));
  }
  const t = dir.total;
  tbody.appendChild(el('tr', { class: 'total' }, [
    el('td', { text: '合計' }),
    el('td', { class: 'num', text: fmtNum(t.count) }),
    el('td', { text: '' }),
    el('td', { class: 'num', text: fmtBytes(t.plain) }),
    el('td', { class: 'num', text: fmtBytes(t.sealed) }),
    el('td', { class: 'num', text: fmtBytes(t.enet) }),
    el('td', { class: 'num', text: fmtBytes(t.wire) }),
    el('td', { class: 'num', text: perS(t.wire) }),
  ]));
  return el('div', { class: 'table' }, [el('table', {}, [
    el('thead', {}, [el('tr', {}, ['種類', '回数', '1個の中身', '中身', '暗号化の後', 'ENet の頭込み（見積もり）',
      '回線を流れる大きさ（見積もり）', '1秒あたり（回線）'].map((h) => el('th', { text: h })))]),
    tbody,
  ])]);
}

/// 終わった試合の通信量を root に描く（m は /matches/{番号} の返事）
export function renderTraffic(root, m) {
  root.replaceChildren();
  const list = m.traffic || [];
  if (!list.length) {
    root.appendChild(el('p', { class: 'muted', text: 'この試合の通信量はありません（数える前のゲームサーバーの試合）。' }));
    return;
  }
  const bot = (seat) => { const p = m.players.find((x) => x.seat === seat); return p ? p.bot : false; };
  const choices = [{ label: '全員', data: mergeSeats(list), seats: list.length }]
    .concat(list.map((s) => ({ label: seatName(s.seat, bot(s.seat)), data: s, seats: 1 })));
  const buttons = el('div', { class: 'segmented' });
  const body = el('div');
  const show = (i) => {
    for (const [j, b] of [...buttons.children].entries()) b.classList.toggle('active', j === i);
    const c = choices[i];
    body.replaceChildren();
    for (const [d, title] of DIRS) {
      const dir = c.data[d];
      const perSeat = c.seats > 0 && m.duration_s > 0 ? dir.total.wire / c.seats / m.duration_s : 0;
      body.appendChild(el('h4', { text: `${title}：${fmtBytes(dir.total.wire)}` +
        (c.seats > 1 ? `（1人あたり ${fmtBytes(perSeat)}/s）` : `（${fmtBytes(perSeat)}/s）`) }));
      body.append(...shareBar(dir.kinds, dir.total.wire));
      body.appendChild(dirTable(dir, m.duration_s));
      if (d === 'up') {
        const u = c.data.udp_in;
        const diff = u.bytes - dir.total.enet;
        body.appendChild(el('p', { class: 'note', text:
          `届いた UDP（サーバーが実際に数えた）：${fmtNum(u.count)} 個・ENet の頭込み ${fmtBytes(u.bytes)}・回線 ${fmtBytes(u.wire)}。` +
          `見積もりの ENet の頭込みとの差は ${diff >= 0 ? '+' : '−'}${fmtBytes(Math.abs(diff))}` +
          '（ENet の確認の返事・ping と、1つの UDP に複数入った分。握手の前と、引っ越しの UDP は入らない）。' }));
      }
    }
  };
  choices.forEach((c, i) => {
    const b = el('button', { type: 'button', text: c.label });
    b.addEventListener('click', () => show(i));
    buttons.appendChild(b);
  });
  root.append(buttons, body);
  show(0);
}

/// 概要のモードごとのまとめを tbody に描く（t は /traffic の返事）
export function renderTrafficStats(tbody, t) {
  tbody.replaceChildren();
  for (const md of t.modes) {
    const none = md.matches === 0;
    tbody.appendChild(el('tr', {}, [
      el('td', { text: MODE_NAMES[md.mode] || md.mode }),
      el('td', { class: 'num', text: `${md.matches} 試合（${md.seats} 席）` }),
      el('td', { class: 'num', text: none ? '-' : fmtBytes(md.up_bytes_per_s) + '/s' }),
      el('td', { class: 'num', text: none ? '-' : fmtBytes(md.down_bytes_per_s) + '/s' }),
      el('td', { class: 'num', text: none ? '-' : fmtBytes(md.match_bytes) }),
    ]));
  }
}
