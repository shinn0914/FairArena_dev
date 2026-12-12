// 管理ページの共通の道具：API を読む・時刻と数の書き方・要素を組む。
// 画面に出す文字は textContent で入れ、HTML として組み立てない（el の text）。

export const API = '/admin/api/v1';

/// ログインが切れた（401）
export class AuthError extends Error {}

/// API を呼ぶ。返事の JSON が読めなければ body は null
export async function api(path, options) {
  const res = await fetch(API + path, Object.assign({ credentials: 'same-origin' }, options));
  let body = null;
  try { body = await res.json(); } catch (e) { body = null; }
  return { status: res.status, body };
}

/// GET して JSON を返す。ログインが切れていたら AuthError、ほかの失敗は Error
export async function getJson(path) {
  const r = await api(path);
  if (r.status === 401) throw new AuthError('ログインが切れました');
  if (r.status !== 200 || !r.body) throw new Error(`${path} が ${r.status} を返しました`);
  return r.body;
}

/// 要素を作る。props の text は textContent、class は className、ほかは属性に入れる
export function el(tag, props = {}, children = []) {
  const e = document.createElement(tag);
  for (const [k, v] of Object.entries(props)) {
    if (k === 'text') e.textContent = v;
    else if (k === 'class') e.className = v;
    else e.setAttribute(k, v);
  }
  for (const c of children) e.appendChild(c);
  return e;
}

/// dl に「名前・値」を並べ直す
export function setFacts(dl, pairs) {
  dl.replaceChildren();
  for (const [name, value, cls] of pairs) {
    dl.appendChild(el('dt', { text: name }));
    dl.appendChild(el('dd', cls ? { text: value, class: cls } : { text: value }));
  }
}

export const fmtTime = (ms) => new Date(ms).toLocaleString('ja-JP');

/// グラフの目盛りの時刻（日付も付けるか）
export function fmtClock(ms, withDate) {
  const d = new Date(ms);
  const hm = `${d.getHours()}:${String(d.getMinutes()).padStart(2, '0')}`;
  return withDate ? `${d.getMonth() + 1}/${d.getDate()} ${hm}` : hm;
}

/// 経った時間（「3時間12分」など）
export function fmtAgo(since, now) {
  const sec = Math.max(0, Math.floor((now - since) / 1000));
  if (sec < 60) return `${sec}秒`;
  const min = Math.floor(sec / 60);
  if (min < 60) return `${min}分`;
  const h = Math.floor(min / 60);
  if (h < 48) return `${h}時間${min % 60}分`;
  return `${Math.floor(h / 24)}日${h % 24}時間`;
}

/// 数（小数 digits けた）。値が無ければ「-」
export function fmtNum(v, digits = 0) {
  return typeof v === 'number' && isFinite(v) ? v.toLocaleString('ja-JP', { maximumFractionDigits: digits, minimumFractionDigits: digits }) : '-';
}

/// MB の値を MB か GB で
export function fmtMb(mb) {
  if (typeof mb !== 'number') return '-';
  return mb >= 1024 ? `${fmtNum(mb / 1024, 1)} GB` : `${fmtNum(mb, 0)} MB`;
}

export const KIND_NAMES = { host: '機械', nginx: 'nginx', gameserver: 'ゲームサーバー', lobby: 'ロビー', matchmaker: 'マッチメイカー', relay: '中継' };
export const KIND_ORDER = ['lobby', 'matchmaker', 'gameserver', 'relay'];
export const STATE_NAMES = { up: '動いている', down: '止まっている', stopped: '止めた' };
export const LEVEL_NAMES = ['情報', '注意', '警告'];

/// サービスの名前（「ゲームサーバー 7800」）
export const serviceName = (kind, port) => `${KIND_NAMES[kind] || kind} ${port}`;

/// 出来事の送り元（"gameserver:7800" → 「ゲームサーバー 7800」、"rank" → 「ランクサーバー」）
export function sourceName(source) {
  if (source === 'rank') return 'ランクサーバー';
  const [kind, port] = source.split(':');
  return port ? serviceName(kind, port) : source;
}

/// サービスを、ロビー・マッチメイカー・ゲームサーバー・中継の順、同じ種類はポートの順に並べる
export function sortServices(list) {
  return list.slice().sort((a, b) =>
    (KIND_ORDER.indexOf(a.kind) - KIND_ORDER.indexOf(b.kind)) || (a.port - b.port));
}

// ---- 試合（M3）----

export const MODE_NAMES = { duel: '1対1', team: '2対2', ffa: '4人戦' };
export const END_NAMES = { score: '決着', grace: '切断の猶予切れ', out: '外れた人が出て決着', closed: '結果なしで閉じた', void: '検知で打ち切り（勝ち負けなし）' };
// 接続の言葉は、ゲームの画面とエラーフローの図にそろえる（A2：接続が切れた・引っ越し・再接続・猶予・443番の中継）
export const OUTCOME_NAMES = { played: '最後まで', dropped: '接続が切れたまま', out: '猶予切れで外れた', kicked: '検知で外した', left: '自分で抜けた' };
export const SEAT_STATE_NAMES = { playing: '遊んでいる', dropped: '接続が切れている（戻れる）', out: '外れた', left: '自分で抜けた' };
export const PHASE_NAMES = { round: 'ラウンド中', interval: '合間', paused: '切断で止めている（猶予）' };
export const CONN_NAMES = { drop: '接続が切れた', back: '再接続で戻った', out: '猶予切れで外れた', migrate: '引っ越し' };

/// 回線の目安（クライアントの左上の警告と同じ値。UI/NetStatusHud.h）
export const LIMITS = { pingWarn: 100, pingCrit: 200, lossWarn: 2, lossCrit: 10, fpsWarn: 60, fpsCrit: 30 };

/// 値が目安に当たるかの文字の色（'' ・ 'warn' ・ 'alert'）。lower なら小さいほど悪い（FPS）
export function level(v, warn, crit, lower = false) {
  if (typeof v !== 'number') return '';
  if (lower) return v < crit ? 'alert' : v < warn ? 'warn' : '';
  return v >= crit ? 'alert' : v >= warn ? 'warn' : '';
}

/// 席の名前（アカウントがまだ無いので、席の番号と人かボットか。番号は 1 から）
export const seatName = (seat, bot) => `席${seat + 1}（${bot ? 'ボット' : '人'}）`;
/// チームの名前（番号は 1 から）
export const teamName = (team) => `チーム${team + 1}`;

/// 長さ（秒）を「1分32秒」のように
export function fmtDuration(sec) {
  if (typeof sec !== 'number' || !isFinite(sec)) return '-';
  const s = Math.max(0, Math.round(sec));
  return s < 60 ? `${s}秒` : `${Math.floor(s / 60)}分${String(s % 60).padStart(2, '0')}秒`;
}

/// セッション ID は長いので、後ろの 6 けただけ出す（全部は title に入れる）
export const shortSession = (sid) => (sid.length > 6 ? '…' + sid.slice(-6) : sid);

// ---- 検知（M4c）----

/// 検知の種類（ゲームサーバーの Detect::Kind と同じ並び）
export const DETECT_KINDS = ['pitch', 'buttons', 'buffer', 'view_ahead', 'speed', 'old_view', 'stuffing'];
export const DETECT_NAMES = {
  pitch: '上下の向きが範囲外', buttons: '使っていないボタン', buffer: 'バッファの申告が上限を超える',
  view_ahead: '届く前の tick を申告', speed: '時間の改造', old_view: '古い tick の申告', stuffing: '入力の詰め込み',
};
/// 表の欄に入れる短い名前
export const DETECT_SHORT = {
  pitch: '向き', buttons: 'ボタン', buffer: 'バッファ', view_ahead: '届く前', speed: '時間', old_view: '古い申告', stuffing: '詰め込み',
};
/// 段（1 ありえない・2 疑わしい・3 数えるだけ）
export const DETECT_STAGES = { pitch: 1, buttons: 1, buffer: 1, view_ahead: 1, speed: 2, old_view: 2, stuffing: 3 };
export const STAGE_NAMES = { 1: 'ありえない', 2: '疑わしい', 3: '数えるだけ' };
/// 外す線（窓や回数の数はゲームサーバーが決めて送る。設計書 6節）
export const DETECT_LINES = {
  pitch: '1回で', buttons: '1回で', buffer: '1回で', view_ahead: '1回で',
  speed: '速い窓が続いたら', old_view: '窓の中で続いたら', stuffing: '越えない（数えるだけ）',
};
export const DETECT_MODE_NAMES = { record: '記録だけ', enforce: '外す', off: '数えていない' };

/// 席の検知を表の1欄にまとめる（{ text, cls, title }）。詰め込みは数えるだけなので、回数には入れない。
/// cls の detect は、表の一番右に置いても折り返さないための印（app.css）
export function detectCell(d) {
  if (!d) return { text: '-', cls: 'detect muted', title: '検知を数えていない' };
  const title = DETECT_KINDS.map((k) => `${DETECT_SHORT[k]} ${d.counts[k] || 0}`).join('・') +
    (typeof d.speed_strikes === 'number' ? `・速い窓が ${d.speed_strikes} 回続いた` : '');
  if (d.line) return { text: `線を越えた（${DETECT_SHORT[d.line] || d.line}）`, cls: 'detect alert', title };
  const n = DETECT_KINDS.filter((k) => k !== 'stuffing').reduce((a, k) => a + (d.counts[k] || 0), 0);
  return n ? { text: `${n} 回`, cls: 'detect warn', title } : { text: '0', cls: 'detect', title };
}

// ---- 通信量（A1）----

/// 通信量の種類の名前。1〜19 はゲームのパケットの種類（Shared/Net/Packets.h の PacketType）、30 は握手、31 は引っ越し
export const TRAFFIC_KIND_NAMES = {
  0: '知らない種類', 1: 'GameStart', 2: 'PlayerInput', 3: 'ShootInput', 4: 'GameState', 5: 'HitResult', 6: 'GameEnd',
  7: 'RoundEnd', 8: 'RoundStart', 9: 'NetSim', 10: 'MapData', 11: 'MapSelect', 12: 'PeerStatus', 13: 'JoinSession',
  14: 'ResumeSession', 15: 'MatchCancelled', 16: 'ClientStats', 17: 'Kicked', 18: 'LeaveMatch', 19: 'PlayerConn',
  30: '暗号化の握手', 31: '引っ越し',
};
export const trafficKindName = (k) => TRAFFIC_KIND_NAMES[k] || `種類 ${k}`;

/// バイト数を B・kB・MB で（1kB＝1000B）
export function fmtBytes(b) {
  if (typeof b !== 'number' || !isFinite(b)) return '-';
  if (b >= 1e6) return `${fmtNum(b / 1e6, 2)} MB`;
  if (b >= 1e3) return `${fmtNum(b / 1e3, 1)} kB`;
  return `${fmtNum(b)} B`;
}
