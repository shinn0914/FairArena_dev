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