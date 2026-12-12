// Authenticated testers share immutable snapshots. Only numeric geometry and catalog
// identifiers cross the bridge. The local compiler independently checks its allowlist.
import { HttpError, json, body } from './http.js';

const keys = (o, names) => o && typeof o === 'object' && !Array.isArray(o) &&
  Object.keys(o).sort().join(' ') === names && Object.keys(o).every(k => /^\w+$/.test(k));
const integer = (n, min, max) => Number.isInteger(n) && n >= min && n <= max;
const point = p => Array.isArray(p) && p.length === 3 && p.every(v => Number.isFinite(v) && Math.abs(v) <= 20000);

export function validMap(p) {
  if (!keys(p, 'player site title v waves') || p.v !== 1 || !point(p.player) ||
      typeof p.site !== 'string' || !/^[\w-]{1,48}$/.test(p.site) ||
      typeof p.title !== 'string' || !p.title.trim() || [...p.title].length > 60 || /[\p{C}\p{Z}]/u.test(p.title.replaceAll(' ', '')) ||
      !Array.isArray(p.waves) || p.waves.length > 64) return false;
  let total = 0;
  for (const w of p.waves) {
    if (!keys(w, 'at count gap pos radius repeat route side speed unit') || !['enemy', 'npc'].includes(w.side) ||
        typeof w.unit !== 'string' || !/^[\w-]{1,96}$/.test(w.unit) ||
        !point(w.pos) || !Array.isArray(w.route) || w.route.length > 32 || !w.route.every(point) ||
        !integer(w.at, 0, 3600) || !integer(w.count, 1, w.side === 'npc' ? 12 : 64) ||
        !integer(w.repeat, 1, 20) || !integer(w.gap, 1, 600) || !integer(w.radius, 0, 150) ||
        !Number.isFinite(w.speed) || w.speed < 0.1 || w.speed > 3) return false;
    total += w.count * w.repeat;
  }
  return total <= 512;
}

export async function mapsRoute(request, env, me, path) {
  if (!me || !['tester', 'dev'].includes(me.role)) throw new HttpError(403, 'tester account required');
  if (path === '/api/maps' && request.method === 'POST') {
    const plan = await body(request);
    if (!validMap(plan)) throw new HttpError(400, 'invalid mission plan');
    const record = await env.DB.prepare('INSERT INTO mission_maps(author,site,title,plan,at) VALUES(?,?,?,?,?) RETURNING id')
      .bind(me.user, plan.site, plan.title, JSON.stringify(plan), Date.now()).first();
    return json(record, 201);
  }
  if (path === '/api/maps' && request.method === 'GET') {
    const rows = await env.DB.prepare('SELECT id,author,site,title,at FROM mission_maps ORDER BY id DESC LIMIT 200').all();
    return json({ maps: rows.results });
  }
  const id = /^\/api\/maps\/([1-9]\d{0,14})$/.exec(path);
  if (id && request.method === 'GET') {
    const row = await env.DB.prepare('SELECT author,plan FROM mission_maps WHERE id=?').bind(Number(id[1])).first();
    if (row) return json({ author: row.author, plan: JSON.parse(row.plan) });
  }
  throw new HttpError(404, 'map not found');
}
