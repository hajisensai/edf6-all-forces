// EDF 全军出击 测试站 (edf6.fushi.moe): the tester and the developer share one page.
//  - builds: installer zips mirrored into R2 (CI after each nightly, or tools/testhub.py publish for a branch build);
//  - cases: what to test, how, and its state; reports: the tester's results with logs / videos attached;
//  - the developer's replies sit under each report.
// Everything is behind a login (ACCOUNTS secret); scripts and the installer use HTTP Basic instead of the cookie.
// The exceptions: /download (share.js), the share package, public so a link to it can be passed around; and reading the
// level plan, the story list and the story outline, so what the groups write can be shown to anyone.
import { loadAccounts, checkLogin, makeSession, readSession, basicUser, secretMatches } from './auth.js';
import { mapsRoute } from './maps.js';
import { listProfiles, profileRoute } from './profile.js';
import { HttpError, json, body } from './http.js';
import { clean, planRoute } from './plan.js';
import { storyRoute } from './story.js';
import { outlineRoute } from './outline.js';
import { withEnglish } from './document-language.js';
import { designRoute } from './design.js';
import { reviewRoute } from './review.js';
import { shareRoute, putSharePart, headSharePart, publishShare, parseRange } from './share.js';
import { decisionsRoute } from './decisions.js';
import { listReports, reportDetail, reportNote, logMessage } from './devreports.js';
import MISSIONS from './missions.json' with { type: 'json' };

const MAX_UPLOAD = 95 * 1024 * 1024;        // the Workers request limit is 100 MB
// Players' feedback from the installer exe (POST /api/exe-feedback, no account): the exe sends its machine id (a salted
// SHA-256 of Windows' MachineGuid, tools/testhub.py machine_id), its version and the logs it collected itself; a note and
// screenshots are optional. Only developers read these reports (author PLAYER_REPORTER). The download page's form that
// came before (author '@download') is gone; migrations/0012 renamed its reports to PLAYER_REPORTER.
const PUBLIC_UPLOAD = 25 * 1024 * 1024;
const PUBLIC_FILES = 5;                     // the logs zip and up to four screenshots
const PLAYER_REPORTER = '@player';
const CALLS_PREFIX = '[d3d-calls] ';  // reserved developer heading in tools/testhub.py
const FEEDBACK_RATE_PREFIX = 'exe-feedback:';
const FEEDBACK_RATE = 20;                   // per source IP and per machine id, each in any hour
const MACHINE_ID = /^[0-9a-f]{64}$/;
const SCREENSHOT = /\.(png|jpe?g|webp|bmp|gif)$/i;
const MAX_CLIENT = 500;
const MAX_NOTE = 20000;
const RESULTS = ['pass', 'fail', 'new', 'info'];
const STATUSES = ['todo', 'verify', 'pass', 'fail', 'done', 'closed'];
// The developer's handling of a report (the page's 处理状态 column): 待处理 / 处理中 / 已修待确认 / 已完成 / 不处理.
export const REPORT_STATUSES = ['open', 'doing', 'verify', 'done', 'closed'];
// The download page and its scripts are public too (share.js: the share package needs no account).
// So are the plan, story and outline pages: anyone may read them, only a group's members (and developers) write.
// And the external review page (/rate.html, src/review.js): anyone reads and scores the published outlines.
const PUBLIC_ASSETS = new Set(['/login.html', '/login.js', '/style.css', '/download.html', '/download.js', '/chunked-download.mjs', '/pack-download.mjs',
  '/plan.html', '/plan.js', '/story.html', '/story.js', '/outline.html', '/outline.js', '/outline-versions.js', '/groups.js',
  '/rate.html', '/rate.js', '/doc-language.js', '/doc-errors.js', '/ui.js', '/people.js', '/design.html', '/design.js']);
const SESSION_DAYS = 60;
// Developers only (src/decisions.js, src/devreports.js): anyone else asking for them goes back to the test page.
const DEV_PAGES = new Map([['/decisions', '/decisions.html'], ['/decisions.html', '/decisions.html'], ['/decisions.js', '/decisions.js'],
  ['/dev', '/dev.html'], ['/dev.html', '/dev.html'], ['/dev.js', '/dev.js']]);

function readLimit(error) {
  return /D1_ERROR:.*daily row read limit/i.test(String(error?.message ?? error));
}

export default {
  async fetch(request, env) {
    try {
      return secured(await route(request, env));
    } catch (e) {
      if (e instanceof HttpError) return secured(json({ error: e.message }, e.status));
      if (readLimit(e)) {
        const seconds = 86400 - Math.floor((Date.now() % 86400000) / 1000);
        return secured(json({ error: 'D1 daily read limit reached. Retry after 00:00 UTC.' },
          503, { 'retry-after': String(seconds) }));
      }
      console.error(e && e.stack || e);
      return secured(json({ error: 'internal error' }, 500));
    }
  },
};

// Every response: no framing, no sniffing, no referrer leaving the site, and for pages only the site's own script and style (no
// inline script at all, so text a player wrote can never run even if some page forgot to treat it as text).
const SECURITY = {
  'content-security-policy': "default-src 'none'; script-src 'self'; style-src 'self'; img-src 'self'; connect-src 'self'; "
    // frame-src: the decision board previews html attachments in an iframe (served sandboxed, decisions.js).
    + "frame-src 'self'; form-action 'self'; base-uri 'none'; frame-ancestors 'none'",
  'x-content-type-options': 'nosniff',
  // same-origin, not no-referrer: under no-referrer the browser sends `Origin: null` with its own form posts (the
  // login), which the cross-site check below would refuse.
  'referrer-policy': 'same-origin',
  'x-frame-options': 'DENY',
};

// A response that sets its own policy keeps it: the decision board's attachments (src/decisions.js) are served under
// `sandbox` (an opaque origin, no cookies, no API) and may be framed by this site's own pages only.
function secured(response) {
  const out = new Response(response.body, response);
  const own = response.headers.has('content-security-policy');
  for (const [k, v] of Object.entries(SECURITY)) {
    if (own && (k === 'content-security-policy' || k === 'referrer-policy')) continue;
    out.headers.set(k, own && k === 'x-frame-options' ? 'SAMEORIGIN' : v);
  }
  return out;
}

async function who(request, env, accounts) {
  const basic = basicUser(request.headers.get('authorization'));
  if (basic) return checkLogin(accounts, basic.user, basic.pass);
  return readSession(request.headers.get('cookie'), env.SESSION_SECRET, accounts);
}

async function route(request, env) {
  if (!env.ACCOUNTS || !env.SESSION_SECRET) return json({ error: 'server not configured' }, 500);   // fail closed
  const accounts = loadAccounts(env);
  const url = new URL(request.url);
  const path = url.pathname;
  const method = request.method;

  // Writes come from this site's own pages or from scripts (no Origin): a page elsewhere cannot post here.
  const origin = request.headers.get('origin');
  if (method !== 'GET' && method !== 'HEAD' && origin && origin !== url.origin) throw new HttpError(403, 'cross-site request');

  if (path === '/login' && method === 'POST') return login(request, env, accounts);
  if (path === '/logout') return redirect('/login.html', { 'set-cookie': 's=; Path=/; Max-Age=0; HttpOnly; Secure; SameSite=Lax' });
  if (PUBLIC_ASSETS.has(path)) return env.ASSETS.fetch(request);
  if (path === '/download') return env.ASSETS.fetch(new Request(new URL('/download.html', url), request));
  // /rate/en, /rate/ja, /rate/zh: the review page in that language (a link to hand out; rate.js reads the suffix).
  if (/^\/rate\/(zh|en|ja)$/.test(path)) return env.ASSETS.fetch(new Request(new URL('/rate.html', url), request));
  // The installer exe has no Origin; a page anywhere (this site's own included) has one and is refused: feedback comes
  // from the exe only, with the logs it collected.
  if (path === '/api/exe-feedback' && method === 'POST') {
    if (origin) throw new HttpError(403, 'feedback is sent from the installer');
    return json(await exeFeedback(request, env), 201);
  }
  if (path.startsWith('/share/') || path === '/download/launcher.exe' || path === '/download/installer.exe' || path === '/download/installer-debug.exe') {
    const out = await shareRoute(request, env, path);
    if (out) return out;
    throw new HttpError(404, 'not found');
  }

  // The installer's store of generated asset groups (pylib/prebuilt.py): an index per key, a blob per file (by its
  // sha256). Public reads (the installer has no account: a first install downloads instead of generating), write-once.
  const pre = /^\/prebuilt\/(?:([0-9a-f]{64})\.json|blob\/([0-9a-f]{64}))$/.exec(path);
  if (pre && (method === 'GET' || method === 'HEAD')) {
    const key = pre[1] ? 'prebuilt/' + pre[1] + '.json' : 'prebuilt/blob/' + pre[2];
    const obj = method === 'HEAD' ? await env.FILES.head(key) : await env.FILES.get(key);
    if (!obj) throw new HttpError(404, 'not found');
    return new Response(method === 'HEAD' ? null : obj.body, { headers: {
      'content-type': pre[1] ? 'application/json' : 'application/octet-stream', 'content-length': String(obj.size),
      'cache-control': 'public, max-age=31536000, immutable',
    } });
  }

  const input = /^\/api\/ci\/release-models\/([0-9a-f]{64})\.zip$/.exec(path);
  if (input && (method === 'GET' || method === 'HEAD')) {
    const auth = request.headers.get('authorization');
    if (!auth?.startsWith('Bearer ')) throw new HttpError(401, 'model reader token required');
    if (!env.EDF6_MODEL_INPUT_TOKEN || !secretMatches(auth.slice(7), env.EDF6_MODEL_INPUT_TOKEN))
      throw new HttpError(403, 'invalid model reader token');
    const key = 'ci/release-models/' + input[1] + '.zip';
    const obj = method === 'HEAD' ? await env.FILES.head(key) : await env.FILES.get(key);
    if (!obj) throw new HttpError(404, 'no such model input');
    return new Response(method === 'HEAD' ? null : obj.body, { headers: {
      'content-type': 'application/zip', 'content-length': String(obj.size), 'cache-control': 'private, no-store',
    } });
  }

  const coopAssets = /^\/api\/ci\/coop-assets\/([0-9a-f]{64})\.zip$/.exec(path);
  if (coopAssets && (method === 'GET' || method === 'HEAD')) {
    const auth = request.headers.get('authorization');
    if (!auth?.startsWith('Bearer ')) throw new HttpError(401, 'coop assets reader token required');
    if (!env.EDF6COOP_ASSETS_TOKEN || !secretMatches(auth.slice(7), env.EDF6COOP_ASSETS_TOKEN))
      throw new HttpError(403, 'invalid coop assets reader token');
    const key = 'ci/coop-assets/' + coopAssets[1] + '.zip';
    const obj = method === 'HEAD' ? await env.FILES.head(key) : await env.FILES.get(key);
    if (!obj) throw new HttpError(404, 'no such coop assets input');
    return new Response(method === 'HEAD' ? null : obj.body, { headers: {
      'content-type': 'application/zip', 'content-length': String(obj.size), 'cache-control': 'private, no-store',
    } });
  }

  const me = await who(request, env, accounts);
  if (path === '/api/review' || path.startsWith('/api/review/')) {
    const out = await reviewRoute(request, env, me, path);
    if (out) return json(out);
    throw new HttpError(404, 'not found');
  }
  // Named document reads use the same visibility rules for visitors and account holders.
  // Invalid Basic credentials must still get a 401.
  if (method === 'GET' && (me || !request.headers.get('authorization'))) {
    if (path === '/api/profiles') return json(await listProfiles(env, me));
    if (path === '/api/missions') return json({ me, missions: MISSIONS });
    const read = { '/api/plan': planRoute, '/api/story': storyRoute, '/api/outline': outlineRoute, '/api/design': designRoute };
    if (Object.hasOwn(read, path)) {
      const result = await read[path](request, env, me, MISSIONS, groupsOf(accounts), path, url);
      return json(withEnglish(path, result, url));
    }
  }
  if (!me) {
    if (path === '/' || path.endsWith('.html')) return redirect('/login.html');
    return json({ error: 'login required' }, 401, { 'www-authenticate': 'Basic realm="edf6-testhub"' });
  }
  const dev = me.role === 'dev';
  const need = (ok) => { if (!ok) throw new HttpError(403, 'developer only'); };

  if (DEV_PAGES.has(path) && method === 'GET') {
    if (!dev) return redirect('/');
    return env.ASSETS.fetch(new Request(new URL(DEV_PAGES.get(path), url), request));
  }
  if (path === '/api/profile' || path === '/api/profile/avatar' || path.startsWith('/avatar/')) {
    const out = await profileRoute(request, env, me, accounts, path);
    if (out) return out;
    throw new HttpError(404, 'not found');
  }
  if (path === '/api/maps' || path.startsWith('/api/maps/')) return mapsRoute(request, env, me, path);
  if (path === '/api/decisions' || path.startsWith('/api/decisions/')) {
    need(dev);
    const out = await decisionsRoute(request, env, me, path, url);
    if (out) return out;
    throw new HttpError(404, 'not found');
  }
  if (path === '/api/dev/reports' && method === 'GET') { need(dev); return json(await listReports(env, url, REPORT_STATUSES)); }
  if (path.startsWith('/api/dev/reports/') && method === 'GET') { need(dev); return json(await reportDetail(env, Number(path.slice(17)))); }
  if (path === '/api/report_note' && method === 'POST') { need(dev); return json(await reportNote(request, env, me)); }
  if (path === '/api/story' || path.startsWith('/api/story/')) {
    const out = await storyRoute(request, env, me, MISSIONS, groupsOf(accounts), path, url);
    if (out) return json(out);
  }
  if (path === '/api/design' || path.startsWith('/api/design/')) {
    const out = await designRoute(request, env, me, MISSIONS, groupsOf(accounts), path, url);
    if (out) return json(out);
  }
  if (path === '/api/outline' || path.startsWith('/api/outline/')) {
    const out = await outlineRoute(request, env, me, MISSIONS, groupsOf(accounts), path, url);
    if (out) return json(out);
  }
  if (path === '/api/state' && method === 'GET') return json(await state(env, me));
  if (path === '/api/latest' && method === 'GET') return json(await latest(env, url.searchParams.get('channel')));
  if (path.startsWith('/dl/') && (method === 'GET' || method === 'HEAD')) return download(request, env, 'builds/' + decodeURIComponent(path.slice(4)));
  if (path.startsWith('/file/') && (method === 'GET' || method === 'HEAD')) return attachment(request, env, Number(path.slice(6)), dev);
  if (path === '/api/report' && method === 'POST') return json(await report(request, env, me));
  if (path === '/api/report/mine' && method === 'GET') return json(await myReports(env, me, url.searchParams.get('ids')));
  if (path === '/api/report/append' && method === 'POST') return json(await appendReport(request, env, me));
  if (path === '/api/report/withdraw' && method === 'POST') return json(await withdrawReport(request, env, me));
  if (path === '/api/report/retract' && method === 'POST') return json(await retractReport(request, env, me));
  if (path === '/api/reply' && method === 'POST') { need(dev); return json(await reply(request, env, me)); }
  if (path === '/api/report_status' && method === 'POST') { need(dev); return json(await reportStatus(request, env, me)); }
  if (path === '/api/case' && method === 'POST') { need(dev); return json(await saveCase(request, env)); }
  const put = /^\/api\/prebuilt\/(?:([0-9a-f]{64})\.json|blob\/([0-9a-f]{64}))$/.exec(path);
  if (put && method === 'PUT') { need(dev); return json(await putPrebuilt(request, env, put[1] ? 'prebuilt/' + put[1] + '.json' : 'prebuilt/blob/' + put[2])); }
  // a wrong index (a key filled with what its inputs do not make) has no other way out: a developer removes it, the next seed fills it again
  if (put && put[1] && method === 'DELETE') { need(dev); await env.FILES.delete('prebuilt/' + put[1] + '.json'); return json({ deleted: true }); }
  if (path === '/api/build' && method === 'PUT') { need(dev); return json(await putBuild(request, env, url)); }
  if (path === '/api/build/start' && method === 'POST') { need(dev); return json(await startBuild(env, url)); }
  if (path === '/api/build/part' && method === 'PUT') { need(dev); return json(await putBuildPart(request, env, url)); }
  if (path === '/api/build/finish' && method === 'POST') { need(dev); return json(await finishBuild(request, env, url)); }
  if (path === '/api/build/abort' && method === 'POST') { need(dev); return json(await abortBuild(env, url)); }
  if (path === '/api/share/part' && method === 'GET') { need(dev); return json(await headSharePart(request, env, url)); }
  if (path === '/api/share/part' && method === 'PUT') { need(dev); return json(await putSharePart(request, env, url)); }
  if (path === '/api/share/publish' && method === 'POST') { need(dev); return json(await publishShare(request, env)); }
  if (path === '/api/reports' && method === 'GET') { need(dev); return json(await reportsSince(env, Number(url.searchParams.get('since') || 0))); }
  if (path === '/api/plan' || path.startsWith('/api/plan/')) {
    const out = await planRoute(request, env, me, MISSIONS, groupsOf(accounts), path, url);
    if (out) return json(out);
  }
  if (method === 'GET') return env.ASSETS.fetch(path === '/' ? new Request(new URL('/index.html', url), request) : request);
  throw new HttpError(404, 'not found');
}

function groupsOf(accounts) {
  return [...new Set([...accounts.values()].map((a) => a.group))].sort();
}

function redirect(to, headers = {}) {
  return new Response(null, { status: 303, headers: { location: to, ...headers } });
}

async function login(request, env, accounts) {
  const form = await request.formData();
  const me = checkLogin(accounts, String(form.get('user') || ''), String(form.get('pass') || ''));
  if (!me) return redirect('/login.html?bad=1');
  const token = await makeSession(accounts.get(me.user), Date.now() + SESSION_DAYS * 864e5, env.SESSION_SECRET);
  return redirect('/', { 'set-cookie': `s=${token}; Path=/; Max-Age=${SESSION_DAYS * 86400}; HttpOnly; Secure; SameSite=Lax` });
}

// ---------------------------------------------------------------- reads

// Only trusted constants go into this SQL fragment. Apply it before pagination
// and before looking up any attachment, including for a former developer.
function visibleReports(dev) {
  return dev ? '1' : `reports.author <> '${PLAYER_REPORTER}' AND reports.dev_only = 0`;
}

async function state(env, me) {
  const reportsQuery = `SELECT * FROM reports WHERE ${visibleReports(me.role === 'dev')} ORDER BY id DESC LIMIT 200`;
  const [builds, cases, reports, files] = await Promise.all([
    env.DB.prepare('SELECT * FROM builds ORDER BY at DESC, id DESC LIMIT 20').all(),
    env.DB.prepare('SELECT * FROM cases ORDER BY sort, id').all(),
    env.DB.prepare(reportsQuery).all(),
    env.DB.prepare(`SELECT id, report_id, name, size FROM files WHERE report_id IN (SELECT id FROM (${reportsQuery}))`).all(),
  ]);
  return {
    me: { user: me.user, role: me.role, group: me.group, private_calls: me.role === 'dev' },
    builds: builds.results, cases: cases.results, reports: attach(reports.results, files.results),
  };
}

function attach(reports, files) {
  const by = new Map(reports.map((r) => [r.id, { ...r, files: [] }]));
  for (const f of files) by.get(f.report_id)?.files.push({ id: f.id, name: f.name, size: f.size });
  return [...by.values()];
}

async function reportsSince(env, since) {
  const reports = await env.DB.prepare('SELECT * FROM reports WHERE id > ?1 ORDER BY id').bind(since).all();
  const files = await env.DB.prepare('SELECT id, report_id, name, size FROM files WHERE report_id > ?1').bind(since).all();
  return { reports: attach(reports.results, files.results) };
}

async function latest(env, channel) {
  const row = channel
    ? await env.DB.prepare('SELECT * FROM builds WHERE channel = ?1 ORDER BY at DESC, id DESC LIMIT 1').bind(channel).first()
    : await env.DB.prepare('SELECT * FROM builds ORDER BY at DESC, id DESC LIMIT 1').first();
  if (!row) throw new HttpError(404, 'no build yet');
  return row;
}

async function download(request, env, key) {
  const hasRange = request.headers.has('range');
  const isHead = request.method === 'HEAD';
  const meta = isHead || hasRange ? await env.FILES.head(key) : await env.FILES.get(key);
  if (!meta) throw new HttpError(404, 'not found');
  const name = key.split('/').pop();
  const etag = meta.httpEtag || '';
  const headers = {
    'content-type': meta.httpMetadata?.contentType || 'application/octet-stream',
    'accept-ranges': 'bytes',
    'content-disposition': `attachment; filename*=UTF-8''${encodeURIComponent(name)}`,
    'cache-control': 'private, no-store',
    ...(etag ? { etag } : {}),
  };
  const ifRange = request.headers.get('if-range');
  const rangeAllowed = !ifRange || (etag && ifRange.trim() === etag);
  const range = rangeAllowed ? parseRange(request.headers.get('range'), meta.size) : null;
  if (range === 'bad') {
    return new Response(null, { status: 416, headers: { ...headers, 'content-range': `bytes */${meta.size}` } });
  }
  const { offset, length } = range || { offset: 0, length: meta.size };
  headers['content-length'] = String(length);
  if (range) headers['content-range'] = `bytes ${offset}-${offset + length - 1}/${meta.size}`;
  if (isHead) return new Response(null, { status: range ? 206 : 200, headers });
  const obj = hasRange ? await env.FILES.get(key, range ? { range: { offset, length } } : {}) : meta;
  if (!obj) throw new HttpError(404, 'not found');
  return new Response(obj.body, { status: range ? 206 : 200, headers });
}

async function attachment(request, env, id, dev) {
  const row = await env.DB.prepare(`SELECT files.r2_key FROM files JOIN reports ON reports.id = files.report_id
    WHERE files.id = ?1 AND ${visibleReports(dev)}`).bind(id).first();
  if (!row) throw new HttpError(404, 'not found');
  return download(request, env, row.r2_key);
}

// ---------------------------------------------------------------- writes

function cleanName(name) {
  const base = String(name || 'file').split(/[\\/]/).pop().replace(/[^\p{L}\p{N}._ -]/gu, '_').slice(0, 120);
  return base || 'file';
}

async function report(request, env, me) {
  const { form, uploads } = await uploadsOf(request);
  const result = String(form.get('result') || '');
  if (!RESULTS.includes(result)) throw new HttpError(400, 'result must be one of ' + RESULTS.join('/'));
  const caseId = Number(form.get('case_id')) || null;
  const note = String(form.get('note') || '').slice(0, MAX_NOTE);
  const version = String(form.get('version') || '').slice(0, 80);
  const source = form.get('source') === 'exe' ? 'exe' : 'web';
  if (!note.trim() && !uploads.length) throw new HttpError(400, '说明和附件至少要有一样');

  // The uploader closes the report first, then appends ZIPs throughout the
  // month. Protect the row from creation, independent of its files or status.
  const devOnly = me.role === 'dev' && note.startsWith(CALLS_PREFIX);
  return createReport(env, { author: me.user, result, note, caseId, version, source, uploads, devOnly });
}

async function sha256Hex(text) {
  const digest = await crypto.subtle.digest('SHA-256', new TextEncoder().encode(text));
  return Array.from(new Uint8Array(digest), (byte) => byte.toString(16).padStart(2, '0')).join('');
}

// One statement charges the source IP and the machine id together, or neither (D1 runs each statement atomically):
// FEEDBACK_RATE per hour each. Charged before the body is read, so a flood costs no parsing.
async function chargeFeedback(env, ip, machine) {
  const now = Date.now();
  const byIp = FEEDBACK_RATE_PREFIX + 'ip:' + await sha256Hex(`${env.SESSION_SECRET}\0exe-feedback\0${ip}`);
  const byMachine = FEEDBACK_RATE_PREFIX + 'm:' + machine;
  const charged = await env.DB.prepare(`INSERT INTO write_log (author, at) SELECT k, ?3 FROM (SELECT ?1 AS k UNION ALL SELECT ?2)
    WHERE (SELECT COUNT(*) FROM write_log WHERE author = ?1 AND at > ?4) < ?5
      AND (SELECT COUNT(*) FROM write_log WHERE author = ?2 AND at > ?4) < ?5`)
    .bind(byIp, byMachine, now, now - 3600000, FEEDBACK_RATE).run();
  if (!charged.meta.changes) throw new HttpError(429, '提交太频繁，请一小时后再试 / too many reports, try again in an hour');
  await env.DB.prepare('DELETE FROM write_log WHERE author >= ?1 AND author < ?2 AND at <= ?3')
    .bind(FEEDBACK_RATE_PREFIX, 'exe-feedback;', now - 3600000).run();
}

async function exeFeedback(request, env) {
  const type = request.headers.get('content-type') || '';
  if (!/^multipart\/form-data\s*;/i.test(type)) throw new HttpError(415, 'multipart/form-data expected');
  const machine = String(request.headers.get('x-edf6-machine') || '').toLowerCase();
  if (!MACHINE_ID.test(machine)) throw new HttpError(400, 'x-edf6-machine (64 hex digits) required');
  if (Number(request.headers.get('content-length') || 0) > PUBLIC_UPLOAD) {
    throw new HttpError(413, '反馈和附件合计不能超过 25 MiB');
  }
  await chargeFeedback(env, request.headers.get('cf-connecting-ip') || 'unknown', machine);

  let total = 0;
  let form;
  try {
    const bounded = request.body.pipeThrough(new TransformStream({
      transform(chunk, controller) {
        total += chunk.byteLength;
        if (total > PUBLIC_UPLOAD) throw new HttpError(413, '反馈和附件合计不能超过 25 MiB');
        controller.enqueue(chunk);
      },
    }));
    form = await new Response(bounded, { headers: { 'content-type': type } }).formData();
  } catch (error) {
    if (total > PUBLIC_UPLOAD) throw new HttpError(413, '反馈和附件合计不能超过 25 MiB');
    throw new HttpError(400, '反馈表单无效');
  }
  const version = clean(form.get('version'), 80);
  if (!version) throw new HttpError(400, 'version required');
  const logs = form.getAll('logs').filter((file) => file instanceof File && file.size > 0);
  if (logs.length !== 1 || !/\.zip$/i.test(logs[0].name)) throw new HttpError(400, 'one logs zip required');
  const magic = new Uint8Array(await logs[0].slice(0, 4).arrayBuffer());
  if (magic[0] !== 0x50 || magic[1] !== 0x4b) throw new HttpError(400, 'logs must be a zip');
  const shots = form.getAll('file').filter((file) => file instanceof File && file.size > 0);
  if (shots.length + 1 > PUBLIC_FILES) throw new HttpError(400, `最多上传 ${PUBLIC_FILES} 个附件（含日志）`);
  if (shots.some((file) => !SCREENSHOT.test(file.name))) throw new HttpError(400, '截图只收 png / jpg / webp / bmp / gif');
  const note = clean(form.get('note'), MAX_NOTE);
  const client = clean(form.get('client'), MAX_CLIENT).replace(/\s+/g, ' ');
  return createReport(env, {
    author: PLAYER_REPORTER, result: 'new', note, caseId: null, version, source: 'exe', uploads: [...logs, ...shots], machine, client,
  });
}

async function createReport(env, { author, result, note, caseId, version, source, uploads, machine = '', client = '', devOnly = false }) {
  const row = await env.DB.prepare(
    `INSERT INTO reports (case_id, author, result, note, version, source, at, machine_id, client, dev_only)
     VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10) RETURNING id, dev_only`,
  ).bind(caseId, author, result, note, version, source, Date.now(), machine, client, devOnly ? 1 : 0).first();
  let files;
  try {
    files = await saveFiles(env, row.id, uploads);
  } catch (error) {
    await env.DB.prepare('DELETE FROM reports WHERE id = ?1').bind(row.id).run();
    throw error;
  }
  if (caseId && result === 'fail') {
    await env.DB.prepare("UPDATE cases SET status = 'fail', updated_at = ?2 WHERE id = ?1").bind(caseId, Date.now()).run();
  }
  return row.dev_only ? { id: row.id, files, dev_only: row.dev_only } : { id: row.id, files };
}

async function uploadsOf(request) {
  const length = Number(request.headers.get('content-length') || 0);
  if (length > MAX_UPLOAD) throw new HttpError(413, `附件总共不能超过 ${MAX_UPLOAD >> 20} MB`);
  const form = await request.formData();
  const uploads = form.getAll('file').filter((f) => typeof f === 'object' && f.size > 0);
  if (uploads.reduce((n, f) => n + f.size, 0) > MAX_UPLOAD) throw new HttpError(413, `附件总共不能超过 ${MAX_UPLOAD >> 20} MB`);
  return { form, uploads };
}

async function saveFiles(env, reportId, uploads) {
  if (!uploads.length) return 0;
  const files = [];
  const keys = [];
  try {
    for (const f of uploads) {
      const name = cleanName(f.name);
      const key = `reports/${reportId}/${crypto.randomUUID().slice(0, 8)}-${name}`;
      keys.push(key);
      await env.FILES.put(key, f.stream(), { httpMetadata: { contentType: f.type || 'application/octet-stream' } });
      files.push(env.DB.prepare('INSERT INTO files (report_id, name, size, r2_key) VALUES (?1, ?2, ?3, ?4)').bind(reportId, name, f.size, key));
    }
    await env.DB.batch(files);
  } catch (error) {
    await Promise.allSettled(keys.map((key) => env.FILES.delete(key)));
    throw error;
  }
  return files.length;
}

// A reporter following up its own reports (a tester, or the community bot that files what players say in the QQ
// group): the developer's reply and handling status, more text and files, or taking a report back while nobody has
// handled it yet. Someone else's report is a 404 (developers may act on any).
async function ownReport(env, me, id) {
  const dev = me.role === 'dev';
  const row = Number.isSafeInteger(id) && id > 0 ? await env.DB.prepare(
    `SELECT * FROM reports WHERE id = ?1 AND ${visibleReports(dev)}`,
  ).bind(id).first() : null;
  if (!row || (!dev && row.author !== me.user)) throw new HttpError(404, 'no such report');
  return row;
}

async function myReports(env, me, ids) {
  const list = [...new Set(String(ids || '').split(',').map(Number).filter((n) => Number.isSafeInteger(n) && n > 0))].slice(0, 100);
  if (!list.length) return { reports: [] };
  const dev = me.role === 'dev';
  const rows = await env.DB.prepare(
    `SELECT id, author, result, status, status_at, reply, reply_at FROM reports
     WHERE id IN (${list.map((_, i) => '?' + (i + 1)).join(',')}) AND ${visibleReports(dev)}`,
  ).bind(...list).all();
  return { reports: rows.results.filter((r) => dev || r.author === me.user) };
}

async function appendReport(request, env, me) {
  const { form, uploads } = await uploadsOf(request);
  const r = await ownReport(env, me, Number(form.get('report_id')));
  // Older uploaders reuse a monthly record by author and title alone. A
  // tester later promoted to developer may have a public namesake.
  if (!r.dev_only && me.role === 'dev' && r.author === me.user && r.note.startsWith(CALLS_PREFIX) &&
      uploads.some((f) => /^d3d-calls-[0-9a-f]{16}(?:-[0-9a-f]{12})?\.zip$/.test(f.name))) {
    throw new HttpError(409, 'call archive requires a private report');
  }
  const note = String(form.get('note') || '').trim();
  if (!note && !uploads.length) throw new HttpError(400, '说明和附件至少要有一样');
  if (note) {
    if (r.note.length >= MAX_NOTE) throw new HttpError(409, '这条反馈的说明已经写满了，请另开一条');
    const stamp = new Date().toISOString().slice(0, 16).replace('T', ' ');
    const next = `${r.note}\n\n—— 补充 ${stamp} UTC ——\n${note}`.slice(0, MAX_NOTE);
    await env.DB.prepare('UPDATE reports SET note = ?2 WHERE id = ?1').bind(r.id, next).run();
  }
  return { id: r.id, files: await saveFiles(env, r.id, uploads) };
}

async function withdrawReport(request, env, me) {
  const { report_id: id } = await body(request);
  const r = await ownReport(env, me, Number(id));
  const done = await env.DB.prepare("UPDATE reports SET status = 'closed', status_at = ?2 WHERE id = ?1 AND status IN ('open', 'doing')")
    .bind(r.id, Date.now()).run();
  if (!done.meta.changes) throw new HttpError(409, '开发者已经处理过这条反馈，撤不回了');
  await logMessage(env, r.id, 'withdraw', me.user, '', 'closed');
  return { ok: true };
}

// Takes back one supplement (a "—— 补充 … UTC ——" section of the note): the last one, or the last one containing
// `contains`. Only while nobody has handled the report; attachments belong to no particular section and stay.
const APPEND_SEP = /\n\n—— 补充 \d{4}-\d{2}-\d{2} \d{2}:\d{2} UTC ——\n/g;

async function retractReport(request, env, me) {
  const { report_id: id, contains } = await body(request);
  const r = await ownReport(env, me, Number(id));
  if (r.status !== 'open' && r.status !== 'doing') throw new HttpError(409, '开发者已经处理过这条反馈，补充撤不回了');
  const note = r.note || '';
  const starts = [...note.matchAll(APPEND_SEP)].map((m, i, all) => ({ from: m.index, len: m[0].length, to: i + 1 < all.length ? all[i + 1].index : note.length }));
  const want = typeof contains === 'string' ? contains : '';
  const hit = starts.filter((p) => !want || note.slice(p.from + p.len, p.to).includes(want)).pop();
  if (!hit) throw new HttpError(404, '没有可以撤回的补充');
  const next = note.slice(0, hit.from) + note.slice(hit.to);
  const done = await env.DB.prepare('UPDATE reports SET note = ?2 WHERE id = ?1 AND note = ?3').bind(r.id, next, note).run();
  if (!done.meta.changes) throw new HttpError(409, '反馈刚被改过，请重试');
  return { ok: true, removed: note.slice(hit.from + hit.len, hit.to).slice(0, 200) };
}

// A reply, and with it (optional) the report's handling status: answering "fixed in …" and marking it done is one step.
// reports.reply keeps the latest reply (the reporter's view, the bot, the installer); every reply and status change also
// goes on the report's timeline (report_messages, the developer console /dev).
async function reply(request, env, me) {
  const { report_id: id, text, status } = await body(request);
  if (status !== undefined) checkReportStatus(status);
  const now = Date.now();
  const r = status === undefined
    ? await env.DB.prepare('UPDATE reports SET reply = ?2, reply_at = ?3 WHERE id = ?1').bind(Number(id), String(text || ''), now).run()
    : await env.DB.prepare('UPDATE reports SET reply = ?2, reply_at = ?3, status = ?4, status_at = ?3 WHERE id = ?1')
      .bind(Number(id), String(text || ''), now, status).run();
  if (!r.meta.changes) throw new HttpError(404, 'no such report');
  await logMessage(env, Number(id), 'reply', me.user, String(text || ''), status === undefined ? '' : status);
  return { ok: true };
}

function checkReportStatus(status) {
  if (!REPORT_STATUSES.includes(status)) throw new HttpError(400, 'status must be one of ' + REPORT_STATUSES.join('/'));
}

async function reportStatus(request, env, me) {
  const { report_id: id, status } = await body(request);
  checkReportStatus(status);
  const old = await env.DB.prepare('SELECT status FROM reports WHERE id = ?1').bind(Number(id)).first();
  if (!old) throw new HttpError(404, 'no such report');
  const r = await env.DB.prepare('UPDATE reports SET status = ?2, status_at = ?3 WHERE id = ?1').bind(Number(id), status, Date.now()).run();
  if (!r.meta.changes) throw new HttpError(404, 'no such report');
  if (old.status !== status) await logMessage(env, Number(id), 'status', me.user, '', status);
  return { ok: true };
}

async function saveCase(request, env) {
  const c = await body(request);
  if (c.status !== undefined && !STATUSES.includes(c.status)) throw new HttpError(400, 'status must be one of ' + STATUSES.join('/'));
  const now = Date.now();
  if (!c.id) {
    if (!c.title) throw new HttpError(400, 'title required');
    const row = await env.DB.prepare(
      'INSERT INTO cases (title, steps, status, dev_note, sort, updated_at) VALUES (?1, ?2, ?3, ?4, ?5, ?6) RETURNING id',
    ).bind(c.title, c.steps || '', c.status || 'todo', c.dev_note || '', Number(c.sort) || 0, now).first();
    return { id: row.id };
  }
  const old = await env.DB.prepare('SELECT * FROM cases WHERE id = ?1').bind(Number(c.id)).first();
  if (!old) throw new HttpError(404, 'no such case');
  const v = { ...old, ...c };
  await env.DB.prepare('UPDATE cases SET title = ?2, steps = ?3, status = ?4, dev_note = ?5, sort = ?6, updated_at = ?7 WHERE id = ?1')
    .bind(old.id, v.title, v.steps, v.status, v.dev_note, Number(v.sort) || 0, now).run();
  return { id: old.id };
}

async function putBuild(request, env, url) {
  const q = url.searchParams;
  const name = cleanName(q.get('name'));
  const version = q.get('version') || '';
  const channel = q.get('channel') || 'nightly';
  if (!/\.zip$/i.test(name) || !version) throw new HttpError(400, 'name=<file>.zip and version= required');
  const notes = decodeURIComponent(request.headers.get('x-notes') || '').slice(0, 20000);
  const data = await request.arrayBuffer();
  if (!data.byteLength) throw new HttpError(400, 'empty body');
  const sha = [...new Uint8Array(await crypto.subtle.digest('SHA-256', data))].map((b) => b.toString(16).padStart(2, '0')).join('');
  const stored = await env.FILES.put('builds/' + name, data, {
    httpMetadata: { contentType: 'application/zip' }, onlyIf: new Headers({ 'If-None-Match': '*' }),
  });
  if (!stored) throw new HttpError(409, 'build name already published; use a new name');
  return recordBuild(env, { name, version, channel, commit: q.get('commit') || '', notes, size: data.byteLength, sha });
}

async function recordBuild(env, b) {
  await env.DB.prepare(
    `INSERT INTO builds (name, version, channel, commit_sha, notes, size, sha256, at) VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8)
     ON CONFLICT(name) DO UPDATE SET version = ?2, channel = ?3, commit_sha = ?4, notes = ?5, size = ?6, sha256 = ?7, at = ?8`,
  ).bind(b.name, b.version, b.channel, b.commit, b.notes, b.size, b.sha, Date.now()).run();
  // At this point both the object and its metadata have committed. Reporting
  // a failed publish would only trigger a conflicting re-upload. The next
  // publish scans the entire surplus, including anything left this time.
  const result = { name: b.name, sha256: b.sha, size: b.size };
  try {
    await pruneBuilds(env, Math.max(1, Math.trunc(Number(env.KEEP_BUILDS)) || 2));
  } catch (error) {
    console.warn('Published build, retention pending', error?.message);
    result.warning = 'Build recorded. Retention cleanup deferred until next publication.';
  }
  return result;
}

// ---- a build bigger than one request (the installer zip passed 100 MB on 2026-10-10, every mirror got 413):
// R2 multipart in three steps. start -> upload id; part N, one request each (R2: every part but the last at least
// 5 MiB and all the same size; the client cuts the zip); finish with the parts' etags, the size and the SHA-256 the
// uploader computed over the whole zip. The worker cannot hash 100+ MB within its CPU budget, so the hash is the
// uploader's: the installer checks the download against it, which covers the way in as well as the way out.

function buildName(url) {
  const name = cleanName(url.searchParams.get('name'));
  if (!/\.zip$/i.test(name)) throw new HttpError(400, 'name=<file>.zip required');
  return name;
}

function uploadLocation(url) {
  const id = url.searchParams.get('upload_id') || '';
  const match = /^([0-9a-f-]{36}):(.+)$/.exec(id);
  if (!match) throw new HttpError(400, 'upload_id required (restart older uploads)');
  return { key: 'build-uploads/' + match[1] + '/' + buildName(url), id: match[2] };
}

function uploadOf(env, url) {
  const { key, id } = uploadLocation(url);
  return env.FILES.resumeMultipartUpload(key, id);
}

async function startBuild(env, url) {
  const token = crypto.randomUUID();
  const up = await env.FILES.createMultipartUpload('build-uploads/' + token + '/' + buildName(url), {
    httpMetadata: { contentType: 'application/zip' },
  });
  return { upload_id: token + ':' + up.uploadId };
}

async function putBuildPart(request, env, url) {
  const part = Number(url.searchParams.get('part'));
  if (!Number.isInteger(part) || part < 1 || part > 10000) throw new HttpError(400, 'part=1..10000 required');
  if (Number(request.headers.get('content-length') || 0) > MAX_UPLOAD) throw new HttpError(413, `a part is at most ${MAX_UPLOAD >> 20} MB`);
  const data = await request.arrayBuffer();
  if (!data.byteLength) throw new HttpError(400, 'empty body');
  const done = await uploadOf(env, url).uploadPart(part, data);
  return { part: done.partNumber, etag: done.etag, size: data.byteLength };
}

async function finishBuild(request, env, url) {
  const q = url.searchParams;
  const name = buildName(url);
  const version = q.get('version') || '';
  if (!version) throw new HttpError(400, 'version= required');
  const { parts, size, sha256 } = await body(request);
  if (!Array.isArray(parts) || !parts.length) throw new HttpError(400, 'parts required');
  if (!/^[0-9a-f]{64}$/.test(String(sha256 || ''))) throw new HttpError(400, 'sha256 (64 hex digits) required');
  const list = parts.map((p) => ({ partNumber: Number(p.part), etag: String(p.etag || '') }));
  const obj = await uploadOf(env, url).complete(list);
  const { key } = uploadLocation(url);
  try {
    if (obj.size !== Number(size)) {
      throw new HttpError(400, `the parts make ${obj.size} bytes, not ${size}: discarded`);
    }
    // Complete into this upload's private key first. Publish a stream only after validation, conditionally:
    // neither a bad size nor a competing upload may replace an already published build of the same name.
    const staged = await env.FILES.get(key);
    const stored = await env.FILES.put('builds/' + name, staged.body, {
      httpMetadata: { contentType: 'application/zip' }, onlyIf: new Headers({ 'If-None-Match': '*' }),
    });
    if (!stored) throw new HttpError(409, 'build name already published; use a new name');
  } finally {
    await env.FILES.delete(key);
  }
  const notes = decodeURIComponent(request.headers.get('x-notes') || '').slice(0, 20000);
  return recordBuild(env, { name, version, channel: q.get('channel') || 'nightly', commit: q.get('commit') || '', notes, size: obj.size, sha: sha256 });
}

async function abortBuild(env, url) {
  await uploadOf(env, url).abort();
  return { ok: true };
}

// Runs after every publish. Keeps the newest `keep` builds of each channel (a run of nightlies must not push out the
// `test` build a tester was sent), then sweeps what failed publishes left behind.
const LEFTOVER_AGE = 24 * 3600 * 1000;      // younger objects may belong to a publish still between its put and its row
async function pruneBuilds(env, keep) {
  const old = await env.DB.prepare(
    `SELECT id, name FROM builds AS b WHERE (SELECT COUNT(*) FROM builds AS n
       WHERE n.channel = b.channel AND (n.at > b.at OR (n.at = b.at AND n.id > b.id))) >= ?1`,
  ).bind(keep).all();
  for (const b of old.results) {
    await env.FILES.delete('builds/' + b.name);
    await env.DB.prepare('DELETE FROM builds WHERE id = ?1').bind(b.id).run();
  }
  const rows = await env.DB.prepare('SELECT name FROM builds').all();
  const live = new Set(rows.results.map((b) => 'builds/' + b.name));
  const before = Date.now() - LEFTOVER_AGE;
  for (const prefix of ['builds/', 'build-uploads/']) {
    const keys = [];
    let cursor;
    do {
      const page = await env.FILES.list({ prefix, cursor });
      for (const o of page.objects) if (!live.has(o.key) && o.uploaded.getTime() < before) keys.push(o.key);
      cursor = page.truncated ? page.cursor : undefined;
    } while (cursor);
    for (let i = 0; i < keys.length; i += 1000) await env.FILES.delete(keys.slice(i, i + 1000));
  }
}

// PUT /api/prebuilt/<key>.json | /api/prebuilt/blob/<sha256>: one object of the installer's store, never replaced (a
// key names its inputs, a blob its bytes: the same upload again is a no-op; the client checks every blob it reads).
const PREBUILT_MAX = 95 * 1024 * 1024;
async function putPrebuilt(request, env, key) {
  const length = Number(request.headers.get('content-length') || 0);
  if (!length) throw new HttpError(400, 'content-length required');
  if (length > PREBUILT_MAX) throw new HttpError(413, 'too large');
  if (await env.FILES.head(key)) { await request.body?.cancel(); return { key, existed: true }; }
  const obj = await env.FILES.put(key, request.body, { onlyIf: new Headers({ 'If-None-Match': '*' }),
    httpMetadata: { contentType: key.endsWith('.json') ? 'application/json' : 'application/octet-stream' } });
  if (!obj) return { key, existed: true };
  if (obj.size !== length) { await env.FILES.delete(key); throw new HttpError(400, `got ${obj.size} bytes, not ${length}`); }
  return { key, size: obj.size };
}
