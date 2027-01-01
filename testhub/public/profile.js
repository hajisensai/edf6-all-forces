'use strict';
// One's own nickname and avatar. The picture is cropped and scaled here, so only a small square is ever uploaded (and
// the photo's metadata, such as where it was taken, stays on this computer).

const $ = (id) => document.getElementById(id);
const SIDE = 256;
let me = null;

function say(text, bad = false) {
  $('state').textContent = text;
  $('state').className = bad ? 'err' : 'muted';
}

function show() {
  People.showMe($('me'), me);
  $('picture').replaceChildren(People.picture(me.user));
  $('removePicture').disabled = !People.of(me.user)?.avatar;
}

async function call(path, options) {
  const res = await fetch(path, { cache: 'no-store', ...options });
  if (res.status === 401) { location.href = '/login.html'; throw new Error('请先登录'); }
  const out = await res.json().catch(() => ({}));
  if (!res.ok) throw new Error(out.error || `HTTP ${res.status}`);
  People.take(out);
  me = out.me;
  if (!me) { location.href = '/login.html'; throw new Error('请先登录'); }
  show();
}

async function change(busy, done, fn) {
  const buttons = [$('file'), $('save'), $('removePicture')];
  for (const b of buttons) b.disabled = true;
  say(busy);
  try { await fn(); say(done); } catch (e) { say('没有成功：' + e.message, true); } finally {
    $('file').disabled = $('save').disabled = false;
    $('removePicture').disabled = !People.of(me.user)?.avatar;
  }
}

async function square(file) {
  let image;
  try { image = await createImageBitmap(file); } catch { throw new Error('这个文件不是能打开的图片'); }
  const side = Math.min(image.width, image.height);
  const canvas = document.createElement('canvas');
  canvas.width = canvas.height = SIDE;
  const g = canvas.getContext('2d');
  g.imageSmoothingQuality = 'high';
  g.drawImage(image, (image.width - side) / 2, (image.height - side) / 2, side, side, 0, 0, SIDE, SIDE);
  image.close();
  const blob = await new Promise((resolve) => { canvas.toBlob(resolve, 'image/png'); });
  if (!blob) throw new Error('图片处理失败');
  return blob;
}

$('file').addEventListener('change', () => {
  const file = $('file').files[0];
  if (!file) return;
  change('上传中……', '头像已更新。', async () => call('/api/profile/avatar', { method: 'PUT', body: await square(file) }))
    .finally(() => { $('file').value = ''; });
});

$('removePicture').addEventListener('click', () => change('处理中……', '头像已去掉。', () => call('/api/profile/avatar', { method: 'DELETE' })));

$('form').addEventListener('submit', (e) => {
  e.preventDefault();
  change('保存中……', '昵称已保存。', async () => {
    await call('/api/profile', { method: 'POST', headers: { 'content-type': 'application/json' }, body: JSON.stringify({ name: $('name').value }) });
    $('name').value = People.of(me.user)?.name || '';
  });
});

call('/api/profiles').then(() => {
  $('login').textContent = me.user;
  $('name').value = People.of(me.user)?.name || '';
  $('name').disabled = $('save').disabled = false;
}).catch((e) => say('加载失败：' + e.message, true));
