// FAIR ARENA 管理ページ（M2c、M3c、M4c）：ログインと、画面（概要・サーバー・試合・回線と公平さ・検知・ログインの記録）の切り替え。
// データは全部 /admin/api/v1 の API から読む（専用の道具も同じ API を読む）。画面ごとの中身は overview.js などにある。
import { api, AuthError } from './api.js';
import * as overview from './overview.js';
import * as servers from './servers.js';
import * as matches from './matches.js';
import * as fairness from './fairness.js';
import * as detections from './detections.js';
import * as logins from './logins.js';

const $ = (id) => document.getElementById(id);
const SCREENS = { overview, servers, matches, fairness, detections, logins };
const ERRORS = {
  login_failed: '管理者名・パスワード・コードのどれかが違います。',
  locked: '失敗が続いたので、この場所からのログインを5分止めています。',
  busy: '混んでいます。少し待ってから、もう一度押してください。',
  no_device: 'この機器（クライアント証明書）は登録されていません。',
  bad_request: '入力の形が違います。',
};

let current = null;   // 開いている画面の名前
let me = null;        // /me の返事

/// 上の帯に出す知らせ（空なら隠す）
function setStatus(text) {
  $('status').textContent = text || '';
  $('status').hidden = !text;
}

/// 画面から渡す道具：失敗したとき（ログインが切れていればログインへ）・うまくいったとき・自分の情報
const ctx = {
  onError(e) {
    if (e instanceof AuthError) { showLogin(); return; }
    setStatus(`読めませんでした：${e.message}。自動で読み直します。`);
  },
  onOk() { setStatus(''); },
  me: () => me,
};

function closeScreen() {
  if (current) SCREENS[current].stop();
  current = null;
  for (const id of Object.keys(SCREENS)) $(id).hidden = true;
}

function showLogin() {
  closeScreen();
  me = null;
  $('tabs').hidden = true;
  $('logout').hidden = true;
  $('who').textContent = '';
  $('login').hidden = false;
  setStatus('');
}

function openScreen(name) {
  closeScreen();
  current = name;
  $(name).hidden = false;
  for (const b of $('tabs').querySelectorAll('button')) b.classList.toggle('active', b.dataset.tab === name);
  try { localStorage.setItem('tab', name); } catch (e) { /* 残せない所でも動く */ }
  SCREENS[name].start(ctx);
}

async function start() {
  let r;
  try { r = await api('/me'); } catch (e) { setStatus('ランクサーバーにつながりません。'); return; }
  if (r.status === 200 && r.body) {
    me = r.body;
    $('login').hidden = true;
    $('tabs').hidden = false;
    $('logout').hidden = false;
    $('who').textContent = 'ログイン中：' + me.name;
    let tab = 'overview';
    try { tab = localStorage.getItem('tab') || tab; } catch (e) { /* 既定の画面 */ }
    openScreen(SCREENS[tab] ? tab : 'overview');
  } else if (r.status === 403) {
    showLogin();
    $('login').hidden = true;
    setStatus(ERRORS.no_device);
  } else {
    showLogin();
  }
}

$('tabs').addEventListener('click', (e) => {
  const name = e.target.dataset && e.target.dataset.tab;
  if (name && SCREENS[name] && name !== current) openScreen(name);
});

$('login-form').addEventListener('submit', async (e) => {
  e.preventDefault();
  $('login-error').textContent = '';
  const r = await api('/login', {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify({ name: $('name').value, password: $('password').value, code: $('code').value }),
  });
  $('password').value = '';
  $('code').value = '';
  if (r.status === 200) { await start(); return; }
  $('login-error').textContent = ERRORS[r.body && r.body.error] || 'ログインできませんでした。';
});

$('logout').addEventListener('click', async () => {
  closeScreen();
  await api('/logout', { method: 'POST', headers: { 'Content-Type': 'application/json' }, body: '{}' });
  showLogin();
});

start();