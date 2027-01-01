'use strict';
// What the pages show for an account: its nickname and avatar (src/profile.js), else its login name and initial. The
// API's answers keep login names; a page turns one into its person only when showing it. Loaded before the page's own
// script, which waits for `People.ready` before its first render (ui.js api() does that by itself).

const People = (() => {
  let by = new Map();
  const en = () => typeof DocLang !== 'undefined' && DocLang.en;

  function take(answer) { by = new Map(answer.profiles.map((p) => [p.user, p])); }

  // No names is no reason to keep a page from opening: it then shows login names.
  const ready = fetch('/api/profiles', { cache: 'no-store' }).then((r) => (r.ok ? r.json() : Promise.reject(new Error(`HTTP ${r.status}`))))
    .then(take).catch((e) => console.error('profiles: ' + e.message));

  const name = (user) => by.get(user)?.name || user;

  function picture(user) {
    const avatar = by.get(user)?.avatar;
    const el = document.createElement(avatar ? 'img' : 'span');
    el.className = 'avatar';
    if (avatar) { el.setAttribute('src', '/avatar/' + avatar); el.setAttribute('alt', ''); } else {
      el.setAttribute('aria-hidden', 'true');
      el.textContent = ([...name(user)].find((c) => /[\p{L}\p{N}]/u.test(c)) || '?').toUpperCase();
    }
    return el;
  }

  // Avatar and name; hovering tells the login name, so a nickname never hides who it is.
  function chip(user) {
    const el = document.createElement('span');
    el.className = 'person';
    if (name(user) !== user) el.title = user;
    el.append(picture(user), name(user));
    return el;
  }

  // The top right corner: who is signed in, a link to one's own nickname and avatar.
  function showMe(el, me) {
    if (!me) { el.textContent = en() ? 'Guest (read only)' : '未登录（只能查看）'; return; }
    const link = document.createElement('a');
    link.href = '/profile.html';
    link.title = en() ? 'Nickname and avatar' : '改昵称和头像';
    link.append(chip(me.user));
    el.replaceChildren(link, me.role === 'dev' ? (en() ? ' (developer)' : '（开发者）') : me.group ? (en() ? ` (group: ${me.group})` : `（${me.group} 组）`) : '');
  }

  return { ready, take, name, chip, picture, showMe, of: (user) => by.get(user) };
})();
