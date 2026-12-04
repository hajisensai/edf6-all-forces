// Story outlines (/outline.html): each group keeps several outlines (numbered from 1, `book`), each its own take on
// the story — mission lines (5/6, 3/4/4.1, a merged line…), each an ordered list of steps, and which lines a line
// follows (drawn as lines merging). An outline is one document, saved whole: every save names the version it was
// edited from, so two people editing at once cannot silently overwrite each other (the later save gets a 409).
// Players' text: cleaned like the plan (clean()), rendered as text only (public/outline.js), rate limited per account.
// Reading is open to everyone, visitors without an account included; writing stays with the group's members and developers.
// A group with nothing written yet is listed only to its own members; an empty outline only to those who can write it.
// A developer can open an outline to every account (`open`: anyone with an account edits it, though only its group and
// developers delete it) and name one the main outline (`main`: its group and it come first and open by default).
// Every line and step can be scored (1..5) and reviewed by any account, once each (a new score replaces its old one;
// stored per group as item "<book>/<id>", so equal ids in two outlines stay apart);
// visitors see only each item's average and how many scored it, not the reviews, who started the outline or who saved it.
// The timeline (时间线) is the outline's own separate chart: rows, a time axis and cards, tied to no line or step.
// Version history: every save is kept (outline_revisions, the newest REVISIONS per outline) with who saved it, when,
// and an optional note; accounts list them, open one, and restore it by saving it again as the newest version.
import { GROUP } from './auth.js';
import { Plan, canWrite, clean, pick, readable, scope } from './plan.js';
import { HttpError, body } from './http.js';

export const TONES = ['edf', 'hazard', 'violet'];
export const OUTLINE_LIMIT = { books: 20, lanes: 12, steps: 100, title: 60, name: 40, note: 1000, stepTitle: 80, tag: 20, body: 4000, review: 1000,
  eras: 30, era: 40, rows: 30, cards: 100, saveNote: 200 };
export const REVISIONS = 200;
const ID = /^[A-Za-z0-9_-]{1,24}$/;

// The outline as stored: only known fields, cleaned and bounded; bad shapes are a 400, not silently dropped.
export function normalize(raw) {
  const L = OUTLINE_LIMIT;
  if (!raw || typeof raw !== 'object' || !Array.isArray(raw.lanes)) throw new HttpError(400, '大纲格式不对');
  if (raw.lanes.length > L.lanes) throw new HttpError(400, `任务线最多 ${L.lanes} 条`);
  const seen = new Set();
  const id = (v) => {
    const s = String(v ?? '');
    if (!ID.test(s) || seen.has(s)) throw new HttpError(400, '大纲里的编号重复或无效，请刷新后重试');
    seen.add(s);
    return s;
  };
  const lanes = raw.lanes.map((l) => {
    if (!l || typeof l !== 'object' || !Array.isArray(l.steps)) throw new HttpError(400, '大纲格式不对');
    if (l.steps.length > L.steps) throw new HttpError(400, `每条任务线最多 ${L.steps} 步`);
    return {
      id: id(l.id),
      name: clean(l.name, L.name) || '（未命名）',
      note: clean(l.note, L.note),
      tone: TONES.includes(l.tone) ? l.tone : 'edf',
      after: Array.isArray(l.after) ? l.after.map(String).slice(0, L.lanes) : [],
      steps: l.steps.map((s) => {
        if (!s || typeof s !== 'object') throw new HttpError(400, '大纲格式不对');
        // A step's own colour (one of TONES) sets it apart inside its line; none = the line's colour.
        const tone = TONES.includes(s.tone) ? { tone: s.tone } : {};
        return { id: id(s.id), title: clean(s.title, L.stepTitle) || '（未命名）', tag: clean(s.tag, L.tag), body: clean(s.body, L.body), ...tone };
      }),
    };
  });
  const laneIds = new Set(lanes.map((l) => l.id));
  for (const l of lanes) l.after = [...new Set(l.after)].filter((a) => a !== l.id && laneIds.has(a));
  const tl = timeline(raw.timeline, id);
  return { title: clean(raw.title, L.title), lanes, ...(tl ? { timeline: tl } : {}) };
}

// The timeline: ordered periods (left to right) and rows (top to bottom), each row's cards in order, a card in one
// period or none. Its own ids share the outline's id space. Nothing in it = not stored.
function timeline(raw, id) {
  const L = OUTLINE_LIMIT;
  if (raw == null) return null;
  const bad = () => new HttpError(400, '时间线格式不对');
  if (typeof raw !== 'object' || !Array.isArray(raw.eras ?? []) || !Array.isArray(raw.rows ?? [])) throw bad();
  const eraList = raw.eras ?? [], rowList = raw.rows ?? [];
  if (eraList.length > L.eras) throw new HttpError(400, `时间段最多 ${L.eras} 个`);
  if (rowList.length > L.rows) throw new HttpError(400, `时间线最多 ${L.rows} 行`);
  const eras = eraList.map((e) => {
    if (!e || typeof e !== 'object') throw bad();
    return { id: id(e.id), name: clean(e.name, L.era) || '（未命名）' };
  });
  const eraIds = new Set(eras.map((e) => e.id));
  const rows = rowList.map((r) => {
    if (!r || typeof r !== 'object' || !Array.isArray(r.cards ?? [])) throw bad();
    const cards = r.cards ?? [];
    if (cards.length > L.cards) throw new HttpError(400, `时间线每行最多 ${L.cards} 张卡片`);
    return {
      id: id(r.id), name: clean(r.name, L.name) || '（未命名）', tone: TONES.includes(r.tone) ? r.tone : 'edf',
      cards: cards.map((c) => {
        if (!c || typeof c !== 'object') throw bad();
        // A period that is not on the axis (deleted meanwhile) = none.
        return { id: id(c.id), title: clean(c.title, L.stepTitle) || '（未命名）', tag: clean(c.tag, L.tag), body: clean(c.body, L.body),
          ...(TONES.includes(c.tone) ? { tone: c.tone } : {}), ...(eraIds.has(String(c.era ?? '')) ? { era: String(c.era) } : {}) };
      }),
    };
  });
  return eras.length || rows.length ? { eras, rows } : null;
}

// Every lane's and step's id in a stored outline.
function items(outline) {
  return new Set(outline ? outline.lanes.flatMap((l) => [l.id, ...l.steps.map((st) => st.id)]) : []);
}

// One outline's scores: per item id { avg, n }; with an account also the reviews (who, score, text, when).
async function ratings(db, me, group, book, outline) {
  const live = items(outline);
  const prefix = book + '/';
  const rows = (await db.prepare('SELECT item, author, score, body, at FROM outline_ratings WHERE grp = ?1 AND substr(item, 1, ?2) = ?3 ORDER BY at')
    .bind(group, prefix.length, prefix).all()).results
    .map((r) => ({ ...r, item: r.item.slice(prefix.length) })).filter((r) => live.has(r.item));
  const sums = {};
  for (const r of rows) {
    const x = (sums[r.item] ||= { sum: 0, n: 0 });
    x.sum += r.score;
    x.n += 1;
  }
  const scores = Object.fromEntries(Object.entries(sums).map(([k, x]) => [k, { avg: Math.round((x.sum / x.n) * 10) / 10, n: x.n }]));
  if (!me) return { scores };
  const reviews = {};
  for (const { item, ...r } of rows) (reviews[item] ||= []).push(r);
  return { scores, reviews };
}

// An outline number from a request: a positive whole number, or 0 / absent = none (a new outline on save).
function bookOf(value) {
  if (value == null || value === '' || value === 0 || value === '0') return 0;
  const n = typeof value === 'string' ? Number(value) : value;
  if (!Number.isSafeInteger(n) || n < 1) throw new HttpError(400, 'bad outline number');
  return n;
}

// Keep a saved version in the history (its row in story_outlines as it is now), and drop what is past REVISIONS.
function keep(db, group, book, note) {
  return [
    db.prepare(`INSERT INTO outline_revisions (grp, book, version, data, saved_by, saved_at, note)
      SELECT grp, book, version, data, updated_by, COALESCE(updated_at, 0), ?3 FROM story_outlines WHERE grp = ?1 AND book = ?2
      ON CONFLICT(grp, book, version) DO NOTHING`).bind(group, book, note),
    db.prepare(`DELETE FROM outline_revisions WHERE grp = ?1 AND book = ?2
      AND version <= (SELECT version FROM story_outlines WHERE grp = ?1 AND book = ?2) - ?3`).bind(group, book, REVISIONS),
  ];
}

// The history of one outline the reader may open (accounts only): newest first, without the outlines themselves.
async function history(db, me, groups, url) {
  const group = url.searchParams.get('group') ?? '';
  if (!GROUP.test(group)) throw new HttpError(400, 'bad group');
  const book = bookOf(url.searchParams.get('book'));
  const shown = await readable(db, me, groups, `SELECT grp FROM story_outlines WHERE ${FILLED}`);
  const row = book && (shown.includes(group) || canWrite(me, group))
    ? await db.prepare('SELECT version, data FROM story_outlines WHERE grp = ?1 AND book = ?2').bind(group, book).first() : null;
  if (!row || (!canWrite(me, group) && !JSON.parse(row.data).lanes.length)) throw new HttpError(404, '没有这份大纲');
  const v = url.searchParams.get('version');
  if (v != null) {
    const r = await db.prepare('SELECT version, data, saved_by, saved_at, note FROM outline_revisions WHERE grp = ?1 AND book = ?2 AND version = ?3')
      .bind(group, book, Number(v)).first();
    if (!r) throw new HttpError(404, '这个版本已经不在历史里了');
    const { data, ...rest } = r;
    return { group, book, ...rest, outline: JSON.parse(data) };
  }
  const rows = (await db.prepare(`SELECT version, saved_by, saved_at, note, json_array_length(data, '$.lanes') AS lanes,
      (SELECT COALESCE(SUM(json_array_length(value, '$.steps')), 0) FROM json_each(data, '$.lanes')) AS steps
      FROM outline_revisions WHERE grp = ?1 AND book = ?2 ORDER BY version DESC`).bind(group, book).all()).results;
  return { group, book, version: row.version, keep: REVISIONS, rows };
}

const WRITES = new Set(['/api/outline/save', '/api/outline/remove', '/api/outline/rate', '/api/outline/unrate', '/api/outline/settings']);

// The groups listed with the main outline's group first, and the group to show when none is named (the main
// outline's when listed, else null: pick() then falls back to the reader's own).
export async function mainFirst(db, shown) {
  const main = await db.prepare(`SELECT grp FROM story_outlines WHERE main = 1 AND ${FILLED} LIMIT 1`).first();
  if (!main || !shown.includes(main.grp)) return [shown, null];
  return [[main.grp, ...shown.filter((g) => g !== main.grp)], main.grp];
}

// Whether a group's story (its 关卡策划 missions and 设定集 entries) is open to every account: it has an open outline.
export async function openGroup(db, grp) {
  return !!(await db.prepare('SELECT 1 AS x FROM story_outlines WHERE grp = ?1 AND open = 1 LIMIT 1').bind(grp).first());
}

// The group a mission / design write acts on: the one named when it is open to every account, else scope() (own group).
export async function openScope(db, me, b) {
  if (me.role !== 'dev' && b.group != null && String(b.group) !== me.group && GROUP.test(String(b.group)) && await openGroup(db, String(b.group))) {
    return String(b.group);
  }
  return scope(me, b.group);
}

// The group a save acts on: an open outline of another group when that is the one named, else scope() (own group).
async function saveScope(db, me, b, book) {
  if (book && me.role !== 'dev' && b.group != null && String(b.group) !== me.group && GROUP.test(String(b.group))) {
    const row = await db.prepare('SELECT open FROM story_outlines WHERE grp = ?1 AND book = ?2').bind(String(b.group), book).first();
    if (row?.open) return String(b.group);
  }
  return scope(me, b.group);
}
const FILLED = "json_array_length(data, '$.lanes') > 0";

export async function outlineRoute(request, env, me, missions, groups, path, url) {
  const db = env.DB;
  if (path === '/api/outline/history' && request.method === 'GET' && me) return history(db, me, groups, url);
  if (path === '/api/outline' && request.method === 'GET') {
    // me = null: a visitor without an account.
    const main = await db.prepare(`SELECT grp, book FROM story_outlines WHERE main = 1 AND ${FILLED} LIMIT 1`).first();
    let shown = await readable(db, me, groups, `SELECT grp FROM story_outlines WHERE ${FILLED}`);
    if (main && shown.includes(main.grp)) shown = [main.grp, ...shown.filter((g) => g !== main.grp)];
    // No group named: the main outline's, else the reader's own, else the first listed.
    const named = url.searchParams.get('group');
    const group = pick(me, named ?? (main && shown.includes(main.grp) ? main.grp : null), shown, groups);
    const member = group != null && canWrite(me, group);
    // The group's outlines: the written ones, and the empty ones too for those who can write them; the main one first.
    const all = group == null ? [] : (await db.prepare('SELECT book, data, author, open, main FROM story_outlines WHERE grp = ?1 ORDER BY main DESC, book').bind(group).all()).results
      .map((r) => ({ book: r.book, author: r.author, open: !!r.open, main: !!r.main, outline: JSON.parse(r.data) })).filter((x) => member || x.outline.lanes.length > 0);
    const asked = bookOf(url.searchParams.get('book'));
    const book = all.some((x) => x.book === asked) ? asked : all[0]?.book ?? 0;
    const row = book ? await db.prepare('SELECT * FROM story_outlines WHERE grp = ?1 AND book = ?2').bind(group, book).first() : null;
    const outline = row ? JSON.parse(row.data) : null;
    // editable: may save this outline; member: may also delete it and start new ones in the group.
    const editable = member || (me != null && !!row?.open);
    return {
      me: me && { user: me.user, role: me.role, group: me.group }, group, groups: shown, editable, member,
      open: !!row?.open, main: !!row?.main,
      books: all.map((x) => ({ book: x.book, title: x.outline.title, lanes: x.outline.lanes.length, open: x.open, main: x.main, author: me ? x.author ?? null : null })),
      book, outline, version: row ? row.version : 0,
      author: me ? row?.author ?? null : null, updated_by: me ? row?.updated_by ?? null : null, updated_at: me ? row?.updated_at ?? null : null,
      ...(row ? await ratings(db, me, group, book, outline) : { scores: {} }),
    };
  }
  if (!WRITES.has(path) || request.method !== 'POST') return null;
  const b = await body(request);
  if (!b || typeof b !== 'object' || Array.isArray(b)) throw new HttpError(400, 'JSON object expected');
  const plan = new Plan(env, me, missions);
  if (path === '/api/outline/rate' || path === '/api/outline/unrate') {
    // Any account rates any group's outline: the item must be in what that outline has saved.
    const group = b.group == null ? '' : String(b.group);
    if (!GROUP.test(group)) throw new HttpError(400, 'bad group');
    const book = bookOf(b.book ?? 1);
    const row = await db.prepare('SELECT data FROM story_outlines WHERE grp = ?1 AND book = ?2').bind(group, book).first();
    const outline = row && JSON.parse(row.data);
    const item = String(b.item ?? '');
    if (!items(outline).has(item)) throw new HttpError(404, '大纲里没有这一项（可能刚被改过或还没保存），请刷新');
    if (path === '/api/outline/rate') {
      const score = b.score;
      if (!Number.isInteger(score) || score < 1 || score > 5) throw new HttpError(400, '评分是 1 到 5 的整数');
      await plan.charge();
      await db.prepare(`INSERT INTO outline_ratings (grp, item, author, score, body, at) VALUES (?1, ?2, ?3, ?4, ?5, ?6)
        ON CONFLICT(grp, item, author) DO UPDATE SET score = ?4, body = ?5, at = ?6`)
        .bind(group, `${book}/${item}`, me.user, score, clean(b.body, OUTLINE_LIMIT.review), Date.now()).run();
    } else {
      await plan.charge();
      await db.prepare('DELETE FROM outline_ratings WHERE grp = ?1 AND item = ?2 AND author = ?3').bind(group, `${book}/${item}`, me.user).run();
    }
    return ratings(db, me, group, book, outline);
  }
  if (path === '/api/outline/settings') {
    // Developers only: open an outline to every account, and name the main one (at most one at a time).
    if (me.role !== 'dev') throw new HttpError(403, '只有开发者能改大纲设置');
    const group = scope(me, b.group);
    const book = bookOf(b.book);
    if (!book) throw new HttpError(400, 'bad outline number');
    const row = await db.prepare('SELECT open, main FROM story_outlines WHERE grp = ?1 AND book = ?2').bind(group, book).first();
    if (!row) throw new HttpError(404, '没有这份大纲');
    const open = typeof b.open === 'boolean' ? b.open : !!row.open;
    const main = typeof b.main === 'boolean' ? b.main : !!row.main;
    await db.batch([
      ...(main ? [db.prepare('UPDATE story_outlines SET main = 0 WHERE main = 1')] : []),
      db.prepare('UPDATE story_outlines SET open = ?3, main = ?4 WHERE grp = ?1 AND book = ?2').bind(group, book, open ? 1 : 0, main ? 1 : 0),
    ]);
    return { group, book, open, main };
  }
  const version = Number.isSafeInteger(b.version) && b.version >= 0 ? b.version : null;
  if (version == null) throw new HttpError(400, '缺少版本号，请刷新后重试');
  const book = bookOf(b.book);
  // Deleting and starting outlines stay with the group; saving an existing one may be open to every account.
  const group = path === '/api/outline/save' ? await saveScope(db, me, b, book) : scope(me, b.group);
  const prefix = book + '/';
  if (path === '/api/outline/remove') {
    if (!book) throw new HttpError(400, 'bad outline number');
    await plan.charge();
    const gone = await db.prepare('DELETE FROM story_outlines WHERE grp = ?1 AND book = ?2 AND version = ?3 RETURNING book')
      .bind(group, book, version).first();
    if (!gone) throw new HttpError(409, '这份大纲刚被别人改过或已经删掉了：刷新看看最新版');
    await db.batch([db.prepare('DELETE FROM outline_ratings WHERE grp = ?1 AND substr(item, 1, ?2) = ?3').bind(group, prefix.length, prefix),
      db.prepare('DELETE FROM outline_revisions WHERE grp = ?1 AND book = ?2').bind(group, book)]);
    return { removed: book };
  }
  const outline = normalize(b.outline);
  const note = clean(b.note, OUTLINE_LIMIT.saveNote);
  await plan.charge();
  const now = Date.now();
  const data = JSON.stringify(outline);
  let saved;
  if (!book) {
    // A new outline: the group's next number.
    if (version !== 0) throw new HttpError(400, '新大纲的版本号应为 0');
    const n = await db.prepare('SELECT COUNT(*) AS n, MAX(book) AS top FROM story_outlines WHERE grp = ?1').bind(group).first();
    if (n.n >= OUTLINE_LIMIT.books) throw new HttpError(400, `每组最多 ${OUTLINE_LIMIT.books} 份大纲`);
    saved = await db.prepare(`INSERT INTO story_outlines (grp, book, data, version, updated_by, updated_at, author) VALUES (?1, ?2, ?3, 1, ?4, ?5, ?4)
      ON CONFLICT(grp, book) DO NOTHING RETURNING book, version`).bind(group, (n.top || 0) + 1, data, me.user, now).first();
    if (!saved) throw new HttpError(409, '别人刚好也新建了一份大纲：请再点一次保存');
    // A number freed by deleting the group's last outline may come back: its old scores and history must not.
    await db.batch([db.prepare('DELETE FROM outline_ratings WHERE grp = ?1 AND substr(item, 1, ?2) = ?3')
      .bind(group, String(saved.book).length + 1, saved.book + '/'),
    db.prepare('DELETE FROM outline_revisions WHERE grp = ?1 AND book = ?2').bind(group, saved.book), ...keep(db, group, saved.book, note)]);
  } else {
    // Compare-and-set on the version the editor loaded, and the new version into the history in the same transaction.
    const [set] = await db.batch([db.prepare(`UPDATE story_outlines SET data = ?3, version = version + 1, updated_by = ?4, updated_at = ?5
      WHERE grp = ?1 AND book = ?2 AND version = ?6`).bind(group, book, data, me.user, now, version), ...keep(db, group, book, note)]);
    if (!set.meta.changes) throw new HttpError(409, '别人刚保存过（或删掉了）这份大纲，你的改动没有存上：刷新看看最新版再改');
    saved = { book, version: version + 1 };
    // A deleted line or step takes its scores with it.
    await db.prepare('DELETE FROM outline_ratings WHERE grp = ?1 AND substr(item, 1, ?2) = ?3 AND substr(item, ?2 + 1) NOT IN (SELECT value FROM json_each(?4))')
      .bind(group, prefix.length, prefix, JSON.stringify([...items(outline)])).run();
  }
  return { book: saved.book, version: saved.version, outline };
}
