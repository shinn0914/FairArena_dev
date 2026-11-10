// FAIR ARENA 管理ページ（M1b）：ログインと、ログインの記録。
// データは全部 /admin/api/v1 の API から読む（専用の道具も同じ API を読む）。
// 画面に出す文字は textContent で入れ、HTML として組み立てない。
'use strict';

const API = '/admin/api/v1';
const $ = (id) => document.getElementById(id);

const RESULTS = {
  ok: '成功', bad_password: 'パスワード違い', bad_code: 'コード違い', unknown_name: '名前違い',
  locked: '止めている間', no_device: '機器が未登録', bad_request: '形の違う要求', disabled: '使えない管理者',
};
const ERRORS = {
  login_failed: '管理者名・パスワード・コードのどれかが違います。',
  locked: '失敗が続いたので、この場所からのログインを5分止めています。',
  busy: '混んでいます。少し待ってから、もう一度押してください。',
  no_device: 'この機器（クライアント証明書）は登録されていません。',
  bad_request: '入力の形が違います。',
};

const fmt = (ms) => new Date(ms).toLocaleString('ja-JP');

async function api(path, options) {
  const res = await fetch(API + path, Object.assign({ credentials: 'same-origin' }, options));
  let body = null;
  try { body = await res.json(); } catch (e) { body = null; }
  return { status: res.status, body };
}

function show(section) {
  $('login').hidden = section !== 'login';
  $('home').hidden = section !== 'home';
  $('logout').hidden = section !== 'home';
}

async function loadHome(me) {
  $('who').textContent = 'ログイン中：' + me.name;
  const p = me.previous_login;
  $('previous').textContent = p
    ? `${fmt(p.ts)}（機器 ${p.device || '-'}・IP ${p.ip}）。その後の失敗 ${me.failures_since} 回`
    : `記録がありません。失敗 ${me.failures_since} 回`;

  const r = await api('/logins?limit=50');
  const tbody = $('logins');
  tbody.replaceChildren();
  for (const row of (r.body && r.body.logins) || []) {
    const tr = document.createElement('tr');
    if (row.result !== 'ok') tr.className = 'fail';
    for (const v of [fmt(row.ts), row.name, RESULTS[row.result] || row.result, row.device || '-', row.ip]) {
      const td = document.createElement('td');
      td.textContent = v;
      tr.appendChild(td);
    }
    tbody.appendChild(tr);
  }
  show('home');
}

async function start() {
  const me = await api('/me');
  if (me.status === 200 && me.body) await loadHome(me.body);
  else if (me.status === 403) { $('who').textContent = ERRORS.no_device; show('none'); }
  else show('login');
}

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
  await api('/logout', { method: 'POST', headers: { 'Content-Type': 'application/json' }, body: '{}' });
  $('who').textContent = '';
  show('login');
});

start();