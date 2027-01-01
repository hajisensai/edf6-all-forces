// 开发者反馈台（/dev.html），照 fushi 的 /dev 处理台搬来：按处理状态分栏、搜索、一行一条带徽标的列表，
// 详情页是原文 + 附件 + 时间线（回复、状态变化、开发者私注、提交者撤回）。只有开发者能进（worker.js 已 need(dev)）。
//
//   GET  /api/dev/reports?status=active|open|doing|verify|done|closed|all&q=&before=   列表（每栏条数 + 一页 PAGE 条）
//   GET  /api/dev/reports/:id                                                          详情
//   POST /api/report_note {report_id, text}                                            开发者私注（只进时间线，提交者看不到）
//
// 回复和改状态仍走 /api/reply、/api/report_status（worker.js），它们同时往 report_messages 记一条，时间线由此而来。
// 反馈正文、附件名都是玩家写的不可信数据：页面只当文本显示。
import { HttpError, body } from './http.js';
import { clean } from './plan.js';
import { reportIdOf } from './decisions.js';

export const ACTIVE = ['open', 'doing', 'verify'];
const PAGE = 100;
const NOTE_MAX = 4000;
const SNIPPET = 160;

// 时间线写一条（回复 / 状态 / 私注 / 撤回）。
export function logMessage(env, reportId, kind, author, text = '', status = '') {
  return env.DB.prepare('INSERT INTO report_messages (report_id, kind, author, body, status, at) VALUES (?1, ?2, ?3, ?4, ?5, ?6)')
    .bind(reportId, kind, author, text, status, Date.now()).run();
}

function search(q) {
  const s = clean(q, 100);
  if (!s) return { sql: '', args: [] };
  const id = /^#?(\d{1,9})$/.exec(s);
  if (id) return { sql: ' AND r.id = ?', args: [Number(id[1])] };
  const like = '%' + s.replace(/[\\%_]/g, (c) => '\\' + c) + '%';
  return { sql: " AND (r.note LIKE ? ESCAPE '\\' OR r.author LIKE ? ESCAPE '\\'"
    + " OR r.author IN (SELECT user FROM profiles WHERE name LIKE ? ESCAPE '\\') OR c.title LIKE ? ESCAPE '\\'"
    + " OR r.machine_id LIKE ? ESCAPE '\\')", args: [like, like, like, like, like] };
}

export async function listReports(env, url, statuses) {
  const status = url.searchParams.get('status') || 'active';
  if (status !== 'active' && status !== 'all' && !statuses.includes(status)) throw new HttpError(400, 'bad status');
  const before = Number(url.searchParams.get('before')) || 0;
  const q = search(url.searchParams.get('q'));
  const where = status === 'active' ? ` AND r.status IN (${ACTIVE.map((s) => `'${s}'`).join(',')})`
    : status === 'all' ? '' : ' AND r.status = ?';
  const args = [...(status === 'active' || status === 'all' ? [] : [status]), ...q.args, ...(before ? [before] : [])];
  // 只用不编号的 ?（D1 与 SQLite 都按出现顺序绑定）。
  const sql = `SELECT r.id, r.case_id, r.author, r.result, r.status, r.source, r.version, r.machine_id, r.client, r.at, r.status_at, r.reply_at,
      substr(r.note, 1, ${SNIPPET}) AS snippet, c.title AS case_title,
      (SELECT COUNT(*) FROM files f WHERE f.report_id = r.id) AS files,
      (SELECT COUNT(*) FROM report_messages m WHERE m.report_id = r.id AND m.kind != 'status') AS messages,
      (SELECT MAX(m.at) FROM report_messages m WHERE m.report_id = r.id) AS last_at
    FROM reports r LEFT JOIN cases c ON c.id = r.case_id WHERE 1 = 1${where}${q.sql}${before ? ' AND r.id < ?' : ''}
    ORDER BY r.id DESC LIMIT ${PAGE + 1}`;
  const [rows, counts] = await Promise.all([
    env.DB.prepare(sql).bind(...args).all(),
    env.DB.prepare(`SELECT r.status, COUNT(*) AS n FROM reports r LEFT JOIN cases c ON c.id = r.case_id WHERE 1 = 1${q.sql}
      GROUP BY r.status`).bind(...q.args).all(),
  ]);
  const by = Object.fromEntries(counts.results.map((c) => [c.status, c.n]));
  const tally = { active: ACTIVE.reduce((s, k) => s + (by[k] || 0), 0), all: counts.results.reduce((s, c) => s + c.n, 0) };
  for (const s of statuses) tally[s] = by[s] || 0;
  const list = rows.results.slice(0, PAGE);
  return { status, counts: tally, reports: list, more: rows.results.length > PAGE ? list[list.length - 1].id : null };
}

export async function reportDetail(env, id) {
  if (!Number.isSafeInteger(id) || id <= 0) throw new HttpError(404, 'no such report');
  const report = await env.DB.prepare('SELECT r.*, c.title AS case_title FROM reports r LEFT JOIN cases c ON c.id = r.case_id WHERE r.id = ?1')
    .bind(id).first();
  if (!report) throw new HttpError(404, 'no such report');
  const [files, messages, decisions, around] = await Promise.all([
    env.DB.prepare('SELECT id, name, size FROM files WHERE report_id = ?1 ORDER BY id').bind(id).all(),
    env.DB.prepare('SELECT id, kind, author, body, status, at FROM report_messages WHERE report_id = ?1 ORDER BY at, id').bind(id).all(),
    // 拍板台上连到这条反馈的事项（kind = feedback，id r<N> 或 source #N，见 decisions.js reportIdOf）。
    env.DB.prepare(`SELECT id, kind, title, source, state, verdict FROM decisions WHERE kind = 'feedback'
      AND (id LIKE ?1 OR source LIKE ?2) ORDER BY created_at`).bind(`r${id}%`, `%${id}%`).all(),
    env.DB.prepare('SELECT (SELECT MAX(id) FROM reports WHERE id < ?1) AS prev, (SELECT MIN(id) FROM reports WHERE id > ?1) AS next').bind(id).first(),
  ]);
  const linked = decisions.results.filter((d) => reportIdOf(d) === id)
    .map((d) => ({ id: d.id, title: d.title, state: d.state, verdict: d.verdict }));
  return { report, files: files.results, messages: messages.results, decisions: linked, prev: around.prev, next: around.next };
}

export async function reportNote(request, env, me) {
  const { report_id: id, text } = await body(request);
  const note = clean(text, NOTE_MAX);
  if (!note) throw new HttpError(400, '批注不能为空');
  const r = Number.isSafeInteger(Number(id)) ? await env.DB.prepare('SELECT id FROM reports WHERE id = ?1').bind(Number(id)).first() : null;
  if (!r) throw new HttpError(404, 'no such report');
  await logMessage(env, r.id, 'note', me.user, note);
  return { ok: true };
}
