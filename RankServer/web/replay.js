// リプレイ（R4・R-5a）：終わった試合の詳しい中身（「試合」の画面）と、終わった試合の1人の検知（「検知」の画面）に出す。
// 落とすときは管理者の版（検知の記録も入ったそのまま）を読み、返事の指紋（X-Replay-Sha256）とブラウザで比べてから保存させる。
// 開く命令は、この機械のクライアントの場所と、ブラウザが落とす場所から作る PowerShell の1行（場所はこのブラウザにだけ残す）。
import { API, AuthError, el, setFacts, fmtTime, fmtBytes } from './api.js';

const S3_NAMES = { none: '送らない', pending: 'まだ送っていない（1時間ごとに送る）', sent: '送った' };
const WHY_NAMES = { expired: '期限が過ぎた', cap: '合計の上限を超えた', disk: 'ディスクの空きが足りない', missing: 'ファイルが無かった' };
const DEFAULT_DIR = '$env:USERPROFILE\\Downloads';

function load(key, def) { try { return localStorage.getItem(key) || def; } catch (e) { return def; } }
function save(key, value) { try { localStorage.setItem(key, value); } catch (e) { /* 残せない所でも動く */ } }

/// PowerShell の '…' に入れる（' は '' にする）
const quote = (s) => `'${s.replace(/'/g, "''")}'`;

/// 開く命令。クライアントのフォルダーへ移って起動し（assets をそこから読むため）、元の場所へ戻る。
/// --profile=replay なので、遊んでいるゲームを開いたままでも別に開ける
export function openCommand(exe, dir, file) {
  const cut = Math.max(exe.lastIndexOf('\\'), exe.lastIndexOf('/'));
  const folder = cut > 0 ? exe.slice(0, cut) : '.';
  const name = exe.slice(cut + 1);
  const target = `${dir.replace(/["`]/g, '').replace(/[\\/]+$/, '')}\\${file}`;   // "…" の中なので $env: は広がる
  return `Push-Location -LiteralPath ${quote(folder)}; & ${quote('.\\' + name)} --profile=replay "--replay=${target}"; Pop-Location`;
}

/// 返事の失敗を、画面に出す文にする
async function failText(res) {
  let code = '';
  try { code = (await res.json()).error; } catch (e) { code = ''; }
  if (code === 'replay_gone') return 'リプレイはもう置いていません（消したか、ファイルがありません）。';
  if (code === 'replay_corrupt') return 'リプレイの中身が DB と合いません（ランクサーバーのログを見てください）。';
  return `リプレイを読めませんでした（${res.status}）。`;
}

/// 落とす：読んで指紋を比べ、合えば保存させる
async function download(id, file, state, ctx) {
  state.textContent = '落としています';
  state.className = 'muted';
  try {
    const res = await fetch(`${API}/replays/${id}`, { credentials: 'same-origin' });
    if (res.status === 401) throw new AuthError('ログインが切れました');
    if (res.status !== 200) {
      state.textContent = await failText(res);
      state.className = 'alert';
      return;
    }
    const data = await res.arrayBuffer();
    const want = (res.headers.get('X-Replay-Sha256') || '').toLowerCase();
    const got = Array.from(new Uint8Array(await crypto.subtle.digest('SHA-256', data)), (b) => b.toString(16).padStart(2, '0')).join('');
    if (!want || got !== want) {
      state.textContent = '落とした中身の指紋が合いません。もう一度落としてください。';
      state.className = 'alert';
      return;
    }
    const url = URL.createObjectURL(new Blob([data], { type: 'application/octet-stream' }));
    const a = el('a', { href: url, download: file });
    document.body.appendChild(a);
    a.click();
    a.remove();
    setTimeout(() => URL.revokeObjectURL(url), 10000);
    state.textContent = `落としました（${fmtBytes(data.byteLength)}・指紋は合っています）`;
    state.className = 'ok';
  } catch (e) {
    if (e instanceof AuthError) { ctx.onError(e); return; }
    state.textContent = `落とせませんでした（${e.message}）。`;
    state.className = 'alert';
  }
}

/// 命令をコピーする
async function copy(text, state) {
  try {
    await navigator.clipboard.writeText(text);
    state.textContent = '開く命令をコピーしました。PowerShell に貼って実行します。';
    state.className = 'ok';
  } catch (e) {
    state.textContent = 'コピーできませんでした。下の命令を選んでコピーしてください。';
    state.className = 'alert';
  }
}

/// box にリプレイを描く。rp は API の replay（null は書かなかった試合）、ctx はページの onError を持つ物
export function renderReplay(box, matchId, rp, ctx) {
  box.replaceChildren();
  const facts = el('dl', { class: 'facts wide' });
  box.appendChild(facts);
  if (!rp) {
    setFacts(facts, [['状態', '書いていない試合です', 'muted']]);
    return;
  }
  setFacts(facts, [
    ['状態', rp.deleted ? `消した（${WHY_NAMES[rp.deleted_why] || rp.deleted_why || '-'}・${fmtTime(rp.deleted)}）` : '置いてある',
      rp.deleted ? 'muted' : ''],
    ['大きさ', fmtBytes(rp.bytes)],
    ['消す日', rp.deleted ? '-' : fmtTime(rp.keep_until)],
    ['確かめ待ち', rp.hold ? 'はい（検知で線を越えた人がいる。最長90日置く）' : 'いいえ', rp.hold ? 'warn' : ''],
    ['S3', S3_NAMES[rp.s3] || rp.s3],
    ['ファイル', rp.file],
  ]);
  if (!rp.available) return;   // 消した・置き場所の無いランクサーバー（手元の開発）

  const exeIn = el('input', { type: 'text', value: load('replay-exe', ''), placeholder: '例：C:\\Games\\FairArena\\US_shushoku.exe', spellcheck: 'false' });
  const dirIn = el('input', { type: 'text', value: load('replay-dir', DEFAULT_DIR), spellcheck: 'false' });
  const cmd = el('code', { class: 'command' });
  const state = el('span', { class: 'muted', role: 'status' });
  const getBtn = el('button', { type: 'button', text: 'リプレイを落とす' });
  const copyBtn = el('button', { type: 'button', class: 'quiet', text: '開く命令をコピー' });
  const update = () => {
    const exe = exeIn.value.trim();
    const dir = dirIn.value.trim() || DEFAULT_DIR;
    save('replay-exe', exe);
    save('replay-dir', dir);
    cmd.textContent = exe ? openCommand(exe, dir, rp.file) : 'クライアント（US_shushoku.exe）の場所を入れると、開く命令ができます。';
    copyBtn.disabled = !exe;
  };
  exeIn.addEventListener('input', update);
  dirIn.addEventListener('input', update);
  getBtn.addEventListener('click', () => download(matchId, rp.file, state, ctx));
  copyBtn.addEventListener('click', () => copy(cmd.textContent, state));
  update();
  box.append(
    el('div', { class: 'replay-actions' }, [getBtn, copyBtn, state]),
    el('div', { class: 'replay-paths' }, [
      el('label', {}, [el('span', { text: 'この機械のクライアント（US_shushoku.exe）の場所' }), exeIn]),
      el('label', {}, [el('span', { text: 'ブラウザが落とす場所' }), dirIn]),
    ]),
    cmd,
    el('p', { class: 'note', text: '管理者の版なので、検知も時間の帯・キルログ・席に出ます。クライアントは --replay が使える新しい版にしてください。' +
      '場所はこのブラウザにだけ残します。' }),
  );
}
