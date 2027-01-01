// Nicknames and avatars. An account (ACCOUNTS secret) stays its login name everywhere: in the tables, in permission
// checks, in the API and in tools/testhub.py. A profile only changes what the pages show for it (public/people.js).
//
//   GET    /api/profiles         {me, profiles: [{user, name, avatar}]}; a visitor gets none (authors are hidden from them)
//   POST   /api/profile {name}   sets one's own nickname; empty = back to the login name
//   PUT    /api/profile/avatar   the picture itself (PNG / JPEG / WebP); the page sends it already cropped to a small square
//   DELETE /api/profile/avatar
//   GET    /avatar/<id>          the picture, any account; the id changes with every upload, so it is cached for good
import { HttpError, body, json } from './http.js';
import { Plan, clean } from './plan.js';

export const NAME_MAX = 24;
export const AVATAR_MAX = 512 * 1024;
// Names the pages themselves give: exe feedback (worker.js PLAYER_REPORTER), the agent and the developer on the board.
const RESERVED = ['@player', 'claude', '开发者', '提交者'];

// Names that look the same are the same: width, case and spaces do not tell two people apart.
const keyOf = (name) => name.normalize('NFKC').toLowerCase().replace(/\s+/gu, '');

// The type comes from the bytes, never from what the sender says: only real pictures are stored and served.
function pictureType(b) {
  const at = (i, ...bytes) => bytes.every((x, k) => b[i + k] === x);
  if (at(0, 0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a)) return 'image/png';
  if (at(0, 0xff, 0xd8, 0xff)) return 'image/jpeg';
  if (at(0, 0x52, 0x49, 0x46, 0x46) && at(8, 0x57, 0x45, 0x42, 0x50)) return 'image/webp';
  return null;
}

// What the pages call an account, for the messages the server words itself.
export async function nameOf(db, user) {
  if (!user) return '别人';
  return (await db.prepare('SELECT name FROM profiles WHERE user = ?1').bind(user).first())?.name || user;
}

export async function listProfiles(env, me) {
  const rows = me ? (await env.DB.prepare('SELECT user, name, avatar FROM profiles').all()).results : [];
  return { me: me && { user: me.user, role: me.role, group: me.group }, profiles: rows };
}

async function saveName(request, env, me, accounts) {
  const given = (await body(request))?.name;
  if (typeof given !== 'string') throw new HttpError(400, 'name expected');
  const name = clean(given, 1000).replace(/\s+/gu, ' ');
  if ([...name].length > NAME_MAX) throw new HttpError(400, `昵称最多 ${NAME_MAX} 个字`);
  const key = name ? keyOf(name) : null;
  if (key && (RESERVED.includes(key) || [...accounts.keys()].some((user) => user !== me.user && keyOf(user) === key))) {
    throw new HttpError(409, '这个昵称不能用，换一个吧');
  }
  try {
    await env.DB.prepare(`INSERT INTO profiles (user, name, name_key, updated_at) VALUES (?1, ?2, ?3, ?4)
      ON CONFLICT(user) DO UPDATE SET name = ?2, name_key = ?3, updated_at = ?4`).bind(me.user, name, key, Date.now()).run();
  } catch (e) {
    if (/UNIQUE constraint failed/i.test(String(e?.message))) throw new HttpError(409, '这个昵称已经有人用了');
    throw e;
  }
}

async function setAvatar(env, me, bytes) {
  const type = bytes && pictureType(bytes);
  if (bytes && !type) throw new HttpError(415, '头像只支持 PNG、JPEG、WebP 图片');
  const id = bytes ? crypto.randomUUID().replaceAll('-', '') : '';
  const old = (await env.DB.prepare('SELECT avatar FROM profiles WHERE user = ?1').bind(me.user).first())?.avatar;
  if (bytes) await env.FILES.put('avatars/' + id, bytes, { httpMetadata: { contentType: type } });
  await env.DB.prepare(`INSERT INTO profiles (user, avatar, updated_at) VALUES (?1, ?2, ?3)
    ON CONFLICT(user) DO UPDATE SET avatar = ?2, updated_at = ?3`).bind(me.user, id, Date.now()).run();
  if (old) await env.FILES.delete('avatars/' + old);
}

async function picture(request) {
  const tooBig = () => new HttpError(413, `头像不能超过 ${AVATAR_MAX / 1024} KB`);
  if (Number(request.headers.get('content-length') || 0) > AVATAR_MAX) throw tooBig();
  const bytes = new Uint8Array(await request.arrayBuffer());
  if (bytes.length > AVATAR_MAX) throw tooBig();
  return bytes;
}

// me is an account here (worker.js); null when the path is not one of these.
export async function profileRoute(request, env, me, accounts, path) {
  const method = request.method;
  const shown = /^\/avatar\/([0-9a-f]{32})$/.exec(path);
  if (shown && method === 'GET') {
    const obj = await env.FILES.get('avatars/' + shown[1]);
    if (!obj) throw new HttpError(404, 'not found');
    return new Response(obj.body, { headers: {
      'content-type': obj.httpMetadata?.contentType || 'application/octet-stream', 'cache-control': 'private, max-age=31536000, immutable',
    } });
  }
  const name = path === '/api/profile' && method === 'POST';
  const avatar = path === '/api/profile/avatar' && (method === 'PUT' || method === 'DELETE');
  if (!name && !avatar) return null;
  await new Plan(env, me, []).charge();
  if (name) await saveName(request, env, me, accounts);
  else await setAvatar(env, me, method === 'PUT' ? await picture(request) : null);
  return json(await listProfiles(env, me));
}
