// 拍板台（/decisions.html，迁移 0011），照 fushi 的拍板台搬来：AI 代理把要开发者拍板的取舍、PR 遗留、反馈分诊写进来，
// 开发者在网页上拍板，代理按结果执行后结单。只有开发者能读写（worker.js 在进来之前已经 need(dev)）。
//
//   GET    /api/decisions?sig=…             全部事项（最近 listMax 条，带留言与 stage）；签名没变回 {sig, same: true}
//   POST   /api/decisions        {items}     代理写入事项（同 id 已存在的跳过，不覆盖）→ {added, skipped}
//   POST   /api/decisions/:id/leftover       登记 PR 遗留，新增即待执行，同 id 只返回原状态
//   GET    /api/decisions/:id                单条
//   POST   /api/decisions/:id    {v, text, base}   网页拍板 / 留言（v ∈ VERDICTS | choice:<key> | clear | note）；
//                                            base = 页面上看到的决定（乐观锁），别人先改了 → 409 verdict_conflict + 最新的这条
//   POST   /api/decisions/:id/note   {text}  代理留言（author = claude）
//   POST   /api/decisions/:id/close  {text, dropped}  结单（处理结果必填）；dropped = 撤回
//   POST   /api/decisions/:id/verdict {v}    代理按开发者留言校正决定
//   POST   /api/decisions/:id/files          附件（multipart，字段 file 可多个；as=claude 是代理传的，否则记为开发者上传并留一条言）
//   GET    /api/decisions/:id/files/:n       取第 n 个附件（CSP sandbox：页面脚本照跑，但读不到本站的 Cookie 与接口）
//   DELETE /api/decisions/:id/files/:n       删第 n 个附件（R2 对象一并删）
//
// 八个决定（docs/agent/decision-board.md 写了代理拿到各个决定后怎么做）：do 做（有 choices 时是 choice:<key>）/ skip 不做 /
// later 以后 / never 永远不做 / explain 没看懂 / mockup 要设计图 / delegate 你定。explain、mockup 在代理留言之后回到待拍。
//
// 文字都是不可信数据（反馈类事项的原文是玩家写的）：清洗后存（plan.js clean：去控制、方向、零宽字符），页面只当文本显示。
import { HttpError, json, body } from './http.js';
import { clean } from './plan.js';

export const DECISION_KINDS = {
  pr: 'PR', leftover: 'PR 遗留', feedback: '反馈', issue: 'Issue', review: '审查', design: '设计', other: '其他',
};
export const DECISION_RECS = { do: '建议做', skip: '建议不做', never: '建议永远不做', later: '建议以后', weigh: '看取舍' };
export const DECISION_VERDICTS = {
  do: '做', choice: '选', skip: '不做', later: '以后', never: '永远不做', explain: '没看懂', mockup: '要设计图', delegate: '你定',
};
export const DECISION_STATES = ['open', 'done', 'dropped'];
export const DECISION_STAGES = [
  ['todo', '待拍'], ['explain', '等解释'], ['exec', '待执行'], ['later', '以后'], ['never', '永远不做'], ['closed', '已结'], ['all', '全部'],
];
export const DECISION_LIMITS = {
  idMax: 40, titleMax: 200, askMax: 6000, prosConsMax: 2000, sourceMax: 500, originalMax: 8000, noteMax: 4000, resolutionMax: 4000,
  choicesMax: 6, choiceLabelMax: 60, listMax: 500, fileMax: 10 * 1024 * 1024, filesMax: 10, fileNameMax: 120, addMax: 50,
};
export const DECISION_ID_RE = /^[A-Za-z0-9_-]{1,40}$/;
const CHOICE_KEY_RE = /^[a-z0-9]{1,8}$/;
const UPLOAD_BODY_MAX = 3 * DECISION_LIMITS.fileMax + 64 * 1024;

// 校验失败：400，消息 invalid: <原因>（CLI 原样打出来）。
const invalid = (why) => new HttpError(400, 'invalid: ' + why);

// 清洗后的文字；超长报错（不悄悄截断：代理写的东西被截了它不会知道）。
function text(v, max, field, { required = false } = {}) {
  if (v === undefined || v === null || v === '') {
    if (required) throw invalid(`${field} 不能为空`);
    return '';
  }
  if (typeof v !== 'string') throw invalid(`${field} 必须是字符串`);
  const s = clean(v, Infinity);
  if (!s && required) throw invalid(`${field} 不能为空`);
  if ([...s].length > max) throw invalid(`${field} 超过 ${max} 字`);
  return s;
}

/** 写入方给的一条事项 → 规范化后的行。不合法抛 400（整批不写）。 */
export function normalizeDecision(input) {
  if (!input || typeof input !== 'object' || Array.isArray(input)) throw invalid('事项必须是对象');
  const id = typeof input.id === 'string' ? input.id.trim() : '';
  if (!DECISION_ID_RE.test(id)) throw invalid(`id 不合法：${String(input.id).slice(0, 60)}（只允许字母数字 _ -，最长 40）`);
  const kind = input.kind ?? 'other';
  if (!Object.hasOwn(DECISION_KINDS, kind)) throw invalid(`${id}: kind 不合法：${String(kind).slice(0, 20)}`);
  const rec = input.rec ?? 'weigh';
  if (!Object.hasOwn(DECISION_RECS, rec)) throw invalid(`${id}: rec 不合法：${String(rec).slice(0, 20)}`);
  let choices = '[]';
  if (input.choices !== undefined && input.choices !== null) {
    if (!Array.isArray(input.choices) || input.choices.length < 2 || input.choices.length > DECISION_LIMITS.choicesMax) {
      throw invalid(`${id}: choices 要 2–${DECISION_LIMITS.choicesMax} 项`);
    }
    const seen = new Set();
    choices = JSON.stringify(input.choices.map((c) => {
      const key = c && typeof c.key === 'string' ? c.key.trim() : '';
      if (!CHOICE_KEY_RE.test(key) || seen.has(key)) throw invalid(`${id}: choice key 不合法或重复：${String(c && c.key).slice(0, 20)}`);
      seen.add(key);
      return { key, label: text(c.label ?? key, DECISION_LIMITS.choiceLabelMax, `${id}: choice label`, { required: true }) };
    }));
  }
  return {
    id, kind, rec, choices,
    title: text(input.title, DECISION_LIMITS.titleMax, `${id}: title`, { required: true }),
    ask: text(input.ask, DECISION_LIMITS.askMax, `${id}: ask`, { required: true }),
    pros: text(input.pros, DECISION_LIMITS.prosConsMax, `${id}: pros`),
    cons: text(input.cons, DECISION_LIMITS.prosConsMax, `${id}: cons`),
    source: text(input.source, DECISION_LIMITS.sourceMax, `${id}: source`),
    original: text(input.original, DECISION_LIMITS.originalMax, `${id}: original`),
  };
}

// ---- 附件 ----

/** 能附的文件：扩展名 → [回包 Content-Type, 展示方式]。只认这张表。md / txt 按纯文本回（浏览器直接看，不触发下载）。 */
export const DECISION_FILE_TYPES = Object.freeze({
  html: ['text/html; charset=utf-8', 'html'], htm: ['text/html; charset=utf-8', 'html'],
  md: ['text/plain; charset=utf-8', 'text'], markdown: ['text/plain; charset=utf-8', 'text'], txt: ['text/plain; charset=utf-8', 'text'],
  png: ['image/png', 'image'], jpg: ['image/jpeg', 'image'], jpeg: ['image/jpeg', 'image'], webp: ['image/webp', 'image'],
  gif: ['image/gif', 'image'], svg: ['image/svg+xml', 'image'],
});

export function decisionFileType(name) {
  const m = /\.([A-Za-z0-9]+)$/.exec(String(name || ''));
  const t = m && Object.hasOwn(DECISION_FILE_TYPES, m[1].toLowerCase()) && DECISION_FILE_TYPES[m[1].toLowerCase()];
  return t ? { ext: m[1].toLowerCase(), type: t[0], view: t[1] } : null;
}

/** files 列 → 合法条目（坏 JSON / 坏条目丢掉；key 必须落在本事项的 decisions/<id>/ 下）。 */
export function parseDecisionFiles(raw, id) {
  let list;
  try { list = JSON.parse(raw || '[]'); } catch { return []; }
  if (!Array.isArray(list)) return [];
  return list.filter((f) => f && typeof f.name === 'string' && typeof f.key === 'string'
    && f.key.startsWith(`decisions/${id}/`) && decisionFileType(f.name));
}

export function parseChoices(raw) {
  try {
    const v = JSON.parse(raw || '[]');
    return Array.isArray(v) ? v : [];
  } catch { return []; }
}

// ---- SQL ----

const INSERT_SQL = `INSERT INTO decisions (id, kind, title, ask, pros, cons, choices, source, original, rec,
    state, created_at, updated_at, verdict, verdict_by, verdict_at)
  VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10, 'open', ?11, ?11, ?12, ?13, ?14)
  ON CONFLICT(id) DO NOTHING RETURNING id`;
const SET_VERDICT_SQL = `UPDATE decisions SET verdict = ?2, choice = ?3, verdict_by = ?4, verdict_at = ?5, updated_at = ?6
  WHERE id = ?1 AND state = 'open'`;
// 乐观锁版：当前决定（写成 v 的形式：'' / 'do' / 'choice:a' …）仍是提交方看到的那个（?7）才写。
const SET_VERDICT_IF_SQL = `${SET_VERDICT_SQL}
  AND (CASE WHEN verdict = 'choice' THEN 'choice:' || choice ELSE verdict END) = ?7`;
const ADD_NOTE_SQL = 'INSERT INTO decision_notes (decision_id, author, account, body, created_at) VALUES (?1, ?2, ?3, ?4, ?5)';
const CLOSE_SQL = "UPDATE decisions SET state = ?2, resolution = ?3, updated_at = ?4 WHERE id = ?1";
const APPEND_FILE_SQL = `UPDATE decisions SET files = json_insert(COALESCE(files, '[]'), '$[#]', json(?2)), updated_at = ?3
  WHERE id = ?1 AND state = 'open' AND json_array_length(COALESCE(files, '[]')) < ?4`;
const REPLACE_FILES_SQL = 'UPDATE decisions SET files = ?2, updated_at = ?3 WHERE id = ?1 AND files = ?4';
const COLUMNS_SQL = `SELECT d.*,
  (SELECT MAX(n.created_at) FROM decision_notes n WHERE n.decision_id = d.id AND n.author = 'claude') AS claude_at FROM decisions d`;

// ---- 流程位置 ----

/** 一条事项在流程里的位置：closed / todo / explain / later / exec。 */
export function decisionStage(row) {
  if (row.state !== 'open') return 'closed';
  if (!row.verdict) return 'todo';
  // 没看懂 / 要设计图：等代理补（解释或附设计图后留言），补完回到待拍。两者同在「等解释」栏。
  if (row.verdict === 'explain' || row.verdict === 'mockup') return (row.claude_at || 0) > (row.verdict_at || 0) ? 'todo' : 'explain';
  if (row.verdict === 'later') return 'later';
  return 'exec';
}

/** 某个栏是否包含这条（never 栏 = 所有拍成永远不做的，含已结，是长期黑名单）。 */
export function inDecisionStage(row, stage) {
  if (stage === 'all') return true;
  if (stage === 'never') return row.verdict === 'never';
  return decisionStage(row) === stage;
}

/** 当前决定写成 v 的形式（'' = 未拍）。乐观锁拿它和 base 比。 */
export function verdictValue(row) {
  if (!row.verdict) return '';
  return row.verdict === 'choice' ? `choice:${row.choice}` : row.verdict;
}

// ---- 读 ----

// 反馈类事项连到的测试站反馈：id 是 r<N>（r123、r123-xxx），或 source 里写着 #N / 纯数字 N。
export function reportIdOf(row) {
  if (row.kind !== 'feedback') return null;
  const m = /^r(\d{1,9})(?:[-_]|$)/.exec(row.id) || /#(\d{1,9})\b/.exec(row.source || '') || /^(\d{1,9})$/.exec((row.source || '').trim());
  return m ? Number(m[1]) : null;
}

async function linkedReports(env, rows) {
  const ids = [...new Set(rows.map(reportIdOf).filter(Boolean))];
  const out = new Map();
  for (let i = 0; i < ids.length; i += 90) {
    const part = ids.slice(i, i + 90);
    const marks = part.map((_, j) => '?' + (j + 1)).join(',');
    const [reports, files] = await Promise.all([
      env.DB.prepare(`SELECT id, case_id, author, result, note, version, source, at, status FROM reports WHERE id IN (${marks})`).bind(...part).all(),
      env.DB.prepare(`SELECT id, report_id, name, size FROM files WHERE report_id IN (${marks}) ORDER BY id`).bind(...part).all(),
    ]);
    for (const r of reports.results) out.set(r.id, { ...r, files: [] });
    for (const f of files.results) out.get(f.report_id)?.files.push({ id: f.id, name: f.name, size: f.size });
  }
  return out;
}

/** 给页面和 CLI 的一条：行 + stage / never / 版本 + 解析过的 choices、附件（不带 R2 key）、留言、连到的反馈。 */
function item(row, notes, report) {
  const files = parseDecisionFiles(row.files, row.id).map((f, n) => ({
    n, name: f.name, bytes: Number(f.bytes) || 0, by: f.by === 'dev' ? 'dev' : '', view: decisionFileType(f.name).view,
    url: `/api/decisions/${row.id}/files/${n}`,
  }));
  const { files: _raw, choices: _c, ...rest } = row;
  return {
    ...rest,
    choices: parseChoices(row.choices),
    files,
    notes: notes.map((n) => ({ id: n.id, author: n.author, account: n.account, body: n.body, created_at: n.created_at })),
    stage: decisionStage(row),
    never: row.verdict === 'never',
    value: verdictValue(row),
    v: `${row.updated_at || 0}.${notes.length}`,
    report: report || null,
  };
}

export async function listDecisions(env) {
  const [rows, notes] = await Promise.all([
    env.DB.prepare(`${COLUMNS_SQL} ORDER BY d.created_at DESC, d.id LIMIT ${DECISION_LIMITS.listMax}`).all(),
    env.DB.prepare(`SELECT * FROM decision_notes WHERE decision_id IN
      (SELECT id FROM decisions ORDER BY created_at DESC, id LIMIT ${DECISION_LIMITS.listMax}) ORDER BY created_at, id`).all(),
  ]);
  const byId = new Map();
  for (const n of notes.results) {
    if (!byId.has(n.decision_id)) byId.set(n.decision_id, []);
    byId.get(n.decision_id).push(n);
  }
  const reports = await linkedReports(env, rows.results);
  return rows.results.map((r) => item(r, byId.get(r.id) || [], reports.get(reportIdOf(r))));
}

export async function getDecision(env, id) {
  if (!DECISION_ID_RE.test(id)) throw new HttpError(404, 'not_found');
  const [row, notes] = await Promise.all([
    env.DB.prepare(`${COLUMNS_SQL} WHERE d.id = ?1`).bind(id).first(),
    env.DB.prepare('SELECT * FROM decision_notes WHERE decision_id = ?1 ORDER BY created_at, id').bind(id).all(),
  ]);
  if (!row) throw new HttpError(404, 'not_found');
  const reports = await linkedReports(env, [row]);
  return item(row, notes.results, reports.get(reportIdOf(row)));
}

// The revision changes in the same transaction as each row, including
// same-millisecond changes. Polls no longer scan the board and its replies.
export async function decisionsSig(env) {
  const r = await env.DB.prepare('SELECT revision FROM decision_revision WHERE id = 1').first();
  return 'r' + r.revision;
}

async function row(env, id) {
  if (!DECISION_ID_RE.test(id)) throw new HttpError(404, 'not_found');
  const r = await env.DB.prepare('SELECT * FROM decisions WHERE id = ?1').bind(id).first();
  if (!r) throw new HttpError(404, 'not_found');
  return r;
}

// ---- 写 ----

function insertDecision(env, d, now, fileBy = null) {
  return env.DB.prepare(INSERT_SQL).bind(d.id, d.kind, d.title, d.ask, d.pros, d.cons, d.choices,
    d.source, d.original, d.rec, now, fileBy ? 'do' : '', fileBy?.user ?? '', fileBy ? now : null);
}

// Only the row returned by INSERT counts. D1 may omit meta.changes, and
// when present the count can include writes by the board revision trigger.
function wasAdded(result, id) {
  const rows = result?.results;
  if (!Array.isArray(rows) || rows.length > 1 || (rows.length && rows[0]?.id !== id))
    throw new HttpError(500, 'invalid_decision_receipt');
  return rows.length === 1;
}

/** PR 遗留只有新增时才带初始决定。重复登记只读取已有记录，连中断后遗留的待拍也不改。 */
async function fileLeftover(env, me, id, input, now) {
  const d = normalizeDecision(input);
  if (d.id !== id || !/^pr\d+-[a-f0-9]{8}$/.test(id) || d.kind !== 'leftover' || d.rec !== 'do' || d.choices !== '[]')
    throw invalid('只接受已确定要做的 PR 遗留');
  const [write, read] = await env.DB.batch([
    insertDecision(env, d, now, me),
    env.DB.prepare(`${COLUMNS_SQL} WHERE d.id = ?1`).bind(id),
  ]);
  const current = read?.results?.[0];
  if (current?.id !== id) throw new HttpError(500, 'missing_decision');
  return { id, added: wasAdded(write, id), state: current.state, stage: decisionStage(current),
    verdict: current.verdict, choice: current.choice };
}

/** 代理写入一批。先全部校验，任一不合法整批不写；同 id 已存在的跳过（不覆盖开发者已拍的结果）。 */
export async function addDecisions(env, list, now) {
  if (!Array.isArray(list) || !list.length) throw invalid('items 必须是非空数组');
  if (list.length > DECISION_LIMITS.addMax) throw invalid(`一次最多 ${DECISION_LIMITS.addMax} 条`);
  const seen = new Set();
  const rows = list.map((raw) => {
    const d = normalizeDecision(raw);
    if (seen.has(d.id)) throw invalid(`本批 id 重复：${d.id}`);
    seen.add(d.id);
    return d;
  });
  const res = await env.DB.batch(rows.map((d) => insertDecision(env, d, now)));
  const added = [];
  const skipped = [];
  rows.forEach((d, i) => (wasAdded(res[i], d.id) ? added : skipped).push(d.id));
  return { added, skipped };
}

function parseVerdict(v, choicesRaw) {
  if (typeof v !== 'string') throw new HttpError(400, 'bad_verdict');
  if (v.startsWith('choice:')) {
    const choice = v.slice(7);
    if (!parseChoices(choicesRaw).some((c) => c.key === choice)) throw new HttpError(400, 'bad_choice');
    return { verdict: 'choice', choice };
  }
  if (!Object.hasOwn(DECISION_VERDICTS, v) || v === 'choice') throw new HttpError(400, 'bad_verdict');
  if (v === 'do' && parseChoices(choicesRaw).length) throw new HttpError(400, 'bad_choice');
  return { verdict: v, choice: '' };
}

/**
 * 网页：拍板（v）并 / 或留言（text）。v = 'note' 只留言；'clear' 撤销决定。
 * base = 提交方页面上看到的决定：别人在这期间改成了别的 → 409 verdict_conflict（决定和留言都不写）；改成的正是同一个就当成功。
 * 只留言不需要锁（留言只增不改）。
 */
export async function submitDecision(env, me, id, { v, text: note, base }, now) {
  const r = await row(env, id);
  if (r.state !== 'open') throw new HttpError(409, 'decision_closed');
  let msg;
  try { msg = text(note, DECISION_LIMITS.noteMax, '留言'); } catch { throw new HttpError(400, 'note_too_long'); }
  if (base !== undefined && base !== null && typeof base !== 'string') throw new HttpError(400, 'bad_base');
  if (v && v !== 'note') {
    const { verdict, choice } = v === 'clear' ? { verdict: '', choice: '' } : parseVerdict(v, r.choices);
    const target = verdict === 'choice' ? `choice:${choice}` : verdict;
    const args = [id, verdict, choice, verdict ? me.user : '', verdict ? now : null, now];
    if (typeof base === 'string' && base !== verdictValue(r)) {
      if (target !== verdictValue(r)) throw new HttpError(409, 'verdict_conflict');
    } else {
      // 读到行之后、写之前别人又改了：条件 UPDATE 不命中。先单独写决定，命中了才写留言。
      const done = typeof base === 'string'
        ? await env.DB.prepare(SET_VERDICT_IF_SQL).bind(...args, base).run()
        : await env.DB.prepare(SET_VERDICT_SQL).bind(...args).run();
      if (!done.meta.changes) throw new HttpError(409, typeof base === 'string' ? 'verdict_conflict' : 'decision_closed');
    }
  } else if (!msg) {
    throw new HttpError(400, 'empty_note');
  }
  if (msg) await env.DB.prepare(ADD_NOTE_SQL).bind(id, 'dev', me.user, msg, now).run();
}

async function claudeNote(env, me, id, note, now) {
  const msg = text(note, DECISION_LIMITS.noteMax, '留言', { required: true });
  await row(env, id);
  await env.DB.prepare(ADD_NOTE_SQL).bind(id, 'claude', me.user, msg, now).run();
}

async function closeDecision(env, id, { text: resolution, dropped }, now) {
  const msg = text(resolution, DECISION_LIMITS.resolutionMax, '处理结果', { required: true });
  await row(env, id);
  await env.DB.prepare(CLOSE_SQL).bind(id, dropped ? 'dropped' : 'done', msg, now).run();
}

async function agentVerdict(env, me, id, v, now) {
  const r = await row(env, id);
  if (r.state !== 'open') throw new HttpError(409, 'decision_closed');
  const { verdict, choice } = parseVerdict(v, r.choices);
  await env.DB.prepare(SET_VERDICT_SQL).bind(id, verdict, choice, me.user, now, now).run();
}

function nonce() {
  return [...crypto.getRandomValues(new Uint8Array(4))].map((b) => b.toString(16).padStart(2, '0')).join('');
}

/** 附件上传：校验扩展名 / 大小 / 总数后写 R2（decisions/<id>/<随机>-<安全名>），逐个原子追加进 files。 */
async function uploadFiles(request, env, me, id, now) {
  if (Number(request.headers.get('content-length') || 0) > UPLOAD_BODY_MAX) throw new HttpError(413, 'file_too_large');
  const r = await row(env, id);
  if (r.state !== 'open') throw new HttpError(409, 'decision_closed');
  let form;
  try { form = await request.formData(); } catch { throw new HttpError(400, 'bad_upload'); }
  const agent = form.get('as') === 'claude';
  const list = form.getAll('file').filter((f) => f && typeof f === 'object' && typeof f.name === 'string' && f.size > 0);
  if (!list.length) throw new HttpError(400, 'no_file');
  if (parseDecisionFiles(r.files, id).length + list.length > DECISION_LIMITS.filesMax) throw new HttpError(400, 'too_many_files');
  for (const f of list) {
    if (!decisionFileType(f.name) || /[\\/]/.test(f.name)) throw new HttpError(400, 'bad_file_type');
    if ([...f.name].length > DECISION_LIMITS.fileNameMax) throw new HttpError(400, 'bad_file_name');
    if (f.size > DECISION_LIMITS.fileMax) throw new HttpError(413, 'file_too_large');
  }
  const names = [];
  for (const f of list) {
    const name = clean(f.name, DECISION_LIMITS.fileNameMax) || 'file.' + decisionFileType(f.name).ext;
    const key = `decisions/${id}/${nonce()}-${name.replace(/[^A-Za-z0-9._-]+/g, '_')}`;
    const type = decisionFileType(name)?.type || decisionFileType(f.name).type;
    await env.FILES.put(key, await f.arrayBuffer(), { httpMetadata: { contentType: type } });
    const entry = { name, type, key, bytes: f.size, ...(agent ? {} : { by: 'dev' }) };
    const done = await env.DB.prepare(APPEND_FILE_SQL).bind(id, JSON.stringify(entry), now, DECISION_LIMITS.filesMax).run();
    if (!done.meta.changes) {
      await env.FILES.delete(key);
      throw new HttpError(409, 'files_changed');
    }
    names.push(name);
  }
  if (!agent) await env.DB.prepare(ADD_NOTE_SQL).bind(id, 'dev', me.user, `上传了附件：${names.join('、')}`, now).run();
  return names;
}

/** 取附件：一律 CSP sandbox（不透明源），只许本站 iframe 预览；nosniff 防按内容猜类型。worker.js 的 secured() 保留这条 CSP。 */
async function fileResponse(env, id, n) {
  const r = await row(env, id);
  const f = parseDecisionFiles(r.files, id)[n];
  if (!f) throw new HttpError(404, 'not_found');
  const obj = await env.FILES.get(f.key);
  if (!obj) throw new HttpError(404, 'not_found');
  return new Response(obj.body, {
    headers: {
      'content-type': decisionFileType(f.name).type,
      'content-security-policy': "sandbox allow-scripts allow-popups allow-forms allow-modals; frame-ancestors 'self'",
      'x-content-type-options': 'nosniff',
      'content-disposition': `inline; filename*=UTF-8''${encodeURIComponent(f.name)}`,
      'cache-control': 'private, max-age=300',
      'referrer-policy': 'no-referrer',
    },
  });
}

async function deleteFile(env, id, n) {
  const r = await row(env, id);
  const list = parseDecisionFiles(r.files, id);
  if (!list[n]) throw new HttpError(404, 'not_found');
  const [gone] = list.splice(n, 1);
  const done = await env.DB.prepare(REPLACE_FILES_SQL).bind(id, JSON.stringify(list), Date.now(), r.files).run();
  if (!done.meta.changes) throw new HttpError(409, 'files_changed');
  await env.FILES.delete(gone.key);
  return gone.name;
}

// 网页写入后回给页面的：这一条的最新状态与新签名（页面只换这一张卡）。
async function fresh(env, id) {
  return { item: await getDecision(env, id), sig: await decisionsSig(env) };
}

/** /api/decisions/** 路由（只给开发者）。返回 Response，不是这里的路径返回 null。 */
export async function decisionsRoute(request, env, me, path, url) {
  const method = request.method;
  const now = Date.now();
  if (path === '/api/decisions') {
    if (method === 'GET') {
      const sig = await decisionsSig(env);
      const asked = url.searchParams.get('sig');
      if (asked && asked === sig) return json({ sig, same: true });
      return json({ sig, items: await listDecisions(env) });
    }
    if (method === 'POST') return json(await addDecisions(env, (await body(request)).items, now));
    return null;
  }
  let m = /^\/api\/decisions\/([A-Za-z0-9_-]{1,40})$/.exec(path);
  if (m && method === 'GET') return json({ item: await getDecision(env, m[1]) });
  if (m && method === 'POST') {
    const data = await body(request);
    try {
      await submitDecision(env, me, m[1], data, now);
    } catch (e) {
      // 冲突 / 已结单：带上最新的这一条，页面换卡让人重看（草稿留在框里）。
      if (e instanceof HttpError && e.status === 409) return json({ error: e.message, ...(await fresh(env, m[1])) }, 409);
      throw e;
    }
    return json(await fresh(env, m[1]));
  }
  m = /^\/api\/decisions\/([A-Za-z0-9_-]{1,40})\/(note|close|verdict|files|leftover)$/.exec(path);
  if (m && method === 'POST') {
    const [, id, what] = m;
    if (what === 'files') return json({ ok: true, names: await uploadFiles(request, env, me, id, now), ...(await fresh(env, id)) });
    const data = await body(request);
    if (what === 'leftover') return json(await fileLeftover(env, me, id, data, now));
    if (what === 'note') await claudeNote(env, me, id, data.text, now);
    else if (what === 'close') await closeDecision(env, id, data, now);
    else await agentVerdict(env, me, id, data.v, now);
    return json({ ok: true });
  }
  m = /^\/api\/decisions\/([A-Za-z0-9_-]{1,40})\/files\/(\d{1,2})$/.exec(path);
  if (m && method === 'GET') return fileResponse(env, m[1], Number(m[2]));
  if (m && method === 'DELETE') return json({ ok: true, removed: await deleteFile(env, m[1], Number(m[2])), ...(await fresh(env, m[1])) });
  return null;
}
