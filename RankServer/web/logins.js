// 「ログインの記録」の画面：前回のログインと、その後の失敗の数、ログインの記録（新しい順）。
import { getJson, el, fmtTime } from './api.js';

const $ = (id) => document.getElementById(id);
const RESULTS = {
  ok: '成功', bad_password: 'パスワード違い', bad_code: 'コード違い', unknown_name: '名前違い',
  locked: '止めている間', no_device: '機器が未登録', bad_request: '形の違う要求', disabled: '使えない管理者',
};

let gen = 0;

export async function start(ctx) {
  const my = ++gen;
  const me = ctx.me();
  const p = me.previous_login;
  $('previous').textContent = p
    ? `${fmtTime(p.ts)}（機器 ${p.device || '-'}・IP ${p.ip}）。その後の失敗 ${me.failures_since} 回`
    : `記録がありません。失敗 ${me.failures_since} 回`;
  try {
    const r = await getJson('/logins?limit=50');
    if (my !== gen) return;
    const tbody = $('login-rows');
    tbody.replaceChildren();
    for (const row of r.logins) {
      tbody.appendChild(el('tr', row.result === 'ok' ? {} : { class: 'fail' },
        [fmtTime(row.ts), row.name, RESULTS[row.result] || row.result, row.device || '-', row.ip].map((v) => el('td', { text: v }))));
    }
    ctx.onOk();
  } catch (e) { ctx.onError(e); }
}

export function stop() { ++gen; }