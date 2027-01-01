'use strict';
// 拍板台（/decisions，只给开发者），照 fushi 的拍板台客户端搬来；接口见 src/decisions.js。
//   - 切栏：本地按 stage / never 过滤，地址栏写 ?stage=，不请求服务端；
//   - 拍板 / 留言：POST /api/decisions/:id {v, text, base}，只换回来的那一张卡；离开当前栏的卡淡出，焦点移到下一条；
//     底部提示可撤销（恢复为上一个决定）；别人先拍了（409）换上最新的卡，留言留在框里；
//   - 同步：页面可见时定期按签名请求列表，切回页面时立即同步；有变化才换卡，正在写的留言与焦点换卡后原样恢复；
//     没发出去的留言存在本浏览器（drafts），刷新也在；
//   - 附件：拖到卡上、在留言框里粘贴截图、或点「上传附件」，逐个上传，传完换卡；
//   - 键盘：J/K 移动，1…6 做 / 方案，X 不做，L 以后，N 永远不做，E 没看懂，D 要设计图，Y 你定，C 写留言，U 撤销，
//     Ctrl+Enter 只发留言，Esc 离开输入框。
// 所有文字（反馈原文是玩家写的）都只进文本节点（ui.js h()），附件 html 在 sandbox iframe 里预览。

const KINDS = { pr: 'PR', leftover: 'PR 遗留', feedback: '反馈', issue: 'Issue', review: '审查', design: '设计', other: '其他' };
const RECS = { do: '建议做', skip: '建议不做', never: '建议永远不做', later: '建议以后', weigh: '看取舍' };
const VERDICTS = { do: '做', choice: '选', skip: '不做', later: '以后', never: '永远不做', explain: '没看懂', mockup: '要设计图', delegate: '你定' };
const STAGES = [['todo', '待拍'], ['explain', '等解释'], ['exec', '待执行'], ['later', '以后'], ['never', '永远不做'], ['closed', '已结'], ['all', '全部']];
const STAGE_LABEL = { todo: '待拍', explain: '等 Claude 解释', mockup: '等 Claude 画设计图', exec: '等 Claude 执行', later: '挂着', closed: '已结' };
const BUTTONS = [['skip', '不做', 'v-skip', 'x'], ['later', '以后', 'v-later', 'l'], ['never', '永远不做', 'v-never', 'n'],
  ['explain', '没看懂', 'v-explain', 'e'], ['mockup', '要设计图', 'v-mockup', 'd'], ['delegate', '你定', 'v-delegate', 'y']];
const REPORT_STATUS = { open: '待处理', doing: '处理中', verify: '已修待确认', done: '已完成', closed: '不处理' };
const RESULTS = { pass: '修好了', fail: '还有问题', new: '新问题', info: '补充信息' };
const ERRORS = {
  decision_closed: '这条已经结单，不能再改', note_too_long: '留言太长了', bad_choice: '方案不存在', bad_verdict: '决定不合法',
  not_found: '这条已不存在', empty_note: '先写点什么再发留言', no_file: '没有可上传的文件', too_many_files: '每条最多 10 个附件',
  bad_file_type: '只收 html / md / txt / 图片', bad_file_name: '文件名太长', file_too_large: '单个文件不能超过 10 MB',
  bad_upload: '上传格式不对', files_changed: '附件刚被改过，请重试', 'request too large': '留言太长了',
};
const UPLOAD_EXT = /\.(html?|md|markdown|txt|png|jpe?g|webp|gif|svg)$/i;
const UPLOAD_ACCEPT = '.html,.htm,.md,.markdown,.txt,.png,.jpg,.jpeg,.webp,.gif,.svg';
const UPLOAD_MAX = 10 * 1024 * 1024;
const SYNC_MS = 18000; // Allow the response and rendering to fit within the 20-second refresh target.
const REPO = 'https://github.com/hajisensai/edf6-all-forces';

const list = document.getElementById('dlist');
const tabs = document.getElementById('dtabs');
const empty = document.getElementById('dempty');
const syncEl = document.getElementById('dsync');
let stage = stageParam(new URLSearchParams(location.search).get('stage'));
let sig = '';
let syncing = false;
let lastSync = 0;
let current = null;

function stageParam(v) { return STAGES.some(([k]) => k === v) ? v : 'todo'; }
function inStage(x, s) { return s === 'all' ? true : s === 'never' ? x.never : x.stage === s; }
function cards() { return [...list.querySelectorAll('article.dcard')]; }
function visibleCards() { return cards().filter((c) => !c.hidden); }
function itemOf(card) { return card && card._item; }
function fmtTime(ms) { return ms ? new Date(ms).toLocaleString('zh-CN', { hour12: false }).replace(/:\d\d$/, '') : ''; }
function fmtSize(n) { return n >= 1 << 20 ? `${(n / 1048576).toFixed(1)} MB` : `${Math.max(1, Math.round(n / 1024))} KB`; }
function err(text) { toast(text, null, 'warn'); }
const draftKey = (id) => 'edf6.decision.' + id;

// ---- 卡片 ----

function sourceNodes(src) {
  if (!src) return [];
  const out = [];
  src.split(/\s*·\s*/).forEach((p, i) => {
    if (i) out.push(' · ');
    const gh = /^https:\/\/github\.com\/[^/]+\/[^/]+\/(pull|issues)\/(\d+)/.exec(p);
    const pr = /^PR\s*#(\d+)$/i.exec(p);
    if (gh) out.push(h('a', { href: p, target: '_blank', rel: 'noopener noreferrer' }, `${gh[1] === 'pull' ? 'PR' : 'Issue'} #${gh[2]}`));
    else if (pr) out.push(h('a', { href: `${REPO}/pull/${pr[1]}`, target: '_blank', rel: 'noopener noreferrer' }, p));
    else if (/^https:\/\//.test(p)) out.push(h('a', { href: p, target: '_blank', rel: 'noopener noreferrer' }, p));
    else out.push(h('span', {}, p));
  });
  return out;
}

function verdictText(x) {
  if (!x.verdict) return '';
  if (x.verdict === 'choice') {
    const c = x.choices.find((y) => y.key === x.choice);
    return `选「${c ? c.label : x.choice}」`;
  }
  return `「${VERDICTS[x.verdict] || x.verdict}」`;
}

// 原文：写入方给的 original 优先；反馈类事项没写就用那条反馈的正文。下面是那条反馈的附件和链接。
function originalNode(x) {
  const r = x.report;
  const text = x.original || (r ? r.note : '');
  if (!text && !r) return null;
  return h('details', { class: 'dorig', open: true }, h('summary', {}, '原文'),
    text ? h('div', { class: 'body' }, text) : null,
    r ? h('p', { class: 'dorig-links' },
      h('a', { href: '/dev?id=' + r.id }, `反馈 #${r.id}`), ` · ${People.name(r.author)} · ${RESULTS[r.result] || r.result} · ${REPORT_STATUS[r.status] || r.status} · ${fmtTime(r.at)}`,
      r.files.length ? [' · 附件：', r.files.map((f, i) => [i ? '、' : '', h('a', { href: '/file/' + f.id }, f.name), ` (${fmtSize(f.size)})`])] : null) : null);
}

function filesNode(x) {
  if (!x.files.length) return null;
  const open = x.stage !== 'closed';
  return h('div', { class: 'dfiles' }, h('b', {}, '附件'), x.files.map((f) => {
    const head = [h('a', { href: f.url, target: '_blank', rel: 'noopener' }, f.name), ' ',
      h('span', { class: 'muted' }, fmtSize(f.bytes) + (f.by === 'dev' ? ' · 开发者上传' : '')),
      open ? h('button', { type: 'button', class: 'linkish dfdel', 'data-n': f.n, title: '删除这个附件' }, '删除') : null];
    if (f.view === 'image') return h('div', { class: 'dfile' }, head, h('a', { href: f.url, target: '_blank', rel: 'noopener' }, h('img', { src: f.url, alt: f.name, loading: 'lazy' })));
    if (f.view === 'html') {
      return h('details', { class: 'dfile', open: true }, h('summary', {}, head),
        h('iframe', { src: f.url, title: f.name, loading: 'lazy', sandbox: 'allow-scripts allow-popups allow-forms allow-modals' }));
    }
    return h('div', { class: 'dfile' }, head);
  }));
}

function card(x) {
  const asked = x.verdict === 'explain' || x.verdict === 'mockup';
  const again = asked && x.stage === 'todo';
  const closed = x.stage === 'closed';
  const btn = (v, label, cls, key) => h('button', { type: 'button', class: `vb ${cls}${x.value === v ? ' on' : ''}`, 'data-v': v, 'data-key': key,
    title: `${label}（快捷键 ${key.toUpperCase()}）` }, label, h('kbd', {}, key.toUpperCase()));
  const draft = drafts.get(draftKey(x.id));
  const ta = closed ? null : h('textarea', { rows: 2, maxlength: 4000, 'aria-label': '留言', id: 'ta-' + x.id,
    placeholder: x.verdict === 'explain' ? '哪里没看懂？写下来 Claude 针对着解释'
      : x.verdict === 'mockup' ? '想看哪部分的设计图？写下来 Claude 照着画（比如两个方案各画一张）'
        : '可选：补充说明，随下面的决定一起提交（Ctrl+Enter 只发留言）' });
  if (ta && draft && draft.text) ta.value = draft.text;
  const el = h('article', {
    class: `dcard st-${x.verdict || 'none'}${closed ? ' closed' : ''}`, id: 'd-' + x.id, 'data-id': x.id, tabindex: -1,
  },
  h('div', { class: 'dhead' },
    h('span', { class: 'badge' }, KINDS[x.kind] || x.kind),
    h('span', { class: `badge rec-${x.rec}` }, RECS[x.rec] || x.rec),
    h('span', { class: `badge stage-${x.stage}${again ? ' re' : ''}` },
      again ? (x.verdict === 'mockup' ? '设计图已附上，请重拍' : '已补充解释，请重拍')
        : STAGE_LABEL[x.stage === 'explain' && x.verdict === 'mockup' ? 'mockup' : x.stage]),
    h('span', { class: 'muted' }, sourceNodes(x.source)), h('span', { class: 'muted' }, '#' + x.id)),
  h('h3', {}, x.title),
  h('div', { class: 'body' }, x.ask),
  originalNode(x),
  filesNode(x),
  x.pros || x.cons ? h('div', { class: 'pc' },
    x.pros ? h('div', {}, h('b', { class: 'up' }, '好处'), ' ', x.pros) : null,
    x.cons ? h('div', {}, h('b', { class: 'err' }, '代价'), ' ', x.cons) : null) : null,
  x.resolution ? h('div', { class: 'dres' }, h('b', {}, `处理结果（${x.state === 'dropped' ? '撤回' : '已结'}）`), h('div', { class: 'body' }, x.resolution)) : null,
  x.verdict ? h('p', { class: 'muted dverdict' }, `${x.verdict_by ? People.name(x.verdict_by) : '开发者'} 定为${verdictText(x)} · ${fmtTime(x.verdict_at)}`) : null,
  x.notes.map((n) => h('div', { class: 'msg ' + (n.author === 'claude' ? 'claude' : 'dev') },
    h('b', {}, n.author === 'claude' ? 'Claude' : (n.account ? People.chip(n.account) : '开发者')), ' ', h('span', { class: 'muted' }, fmtTime(n.created_at)),
    h('div', { class: 'body' }, n.body))),
  closed ? null : h('div', { class: 'dform' }, ta,
    h('div', { class: 'vrow' },
      x.choices.length ? x.choices.map((c, i) => btn('choice:' + c.key, c.label, 'v-do', String(i + 1))) : btn('do', '做', 'v-do', '1'),
      BUTTONS.map(([v, label, cls, key]) => btn(v, label, cls, key)),
      h('span', { class: 'vsp' }),
      x.verdict ? h('button', { type: 'button', class: 'vb v-clear', 'data-v': 'clear', 'data-key': 'u', title: '撤销决定（快捷键 U）' }, '撤销决定') : null,
      h('button', { type: 'button', class: 'vb v-note', 'data-v': 'note', title: '只发留言，不改决定（Ctrl+Enter）' }, '只留言'))),
  closed ? null : h('div', { class: 'dupload' },
    h('label', { class: 'dpick' }, '上传附件', h('input', { type: 'file', multiple: true, accept: UPLOAD_ACCEPT })),
    h('span', { class: 'muted' }, '也可以把文件拖到这张卡上，或在留言框里粘贴截图（html / md / txt / 图片，单个 ≤ 10 MB）')));
  el._item = x;
  return el;
}

// 换卡：保留框里的字、焦点与光标。
function swap(old, x) {
  const el = card(x);
  const oldTa = old.querySelector('textarea');
  const newTa = el.querySelector('textarea');
  const focused = oldTa && document.activeElement === oldTa;
  if (oldTa && newTa && oldTa.value) { newTa.value = oldTa.value; grow(newTa); }
  el.hidden = !inStage(x, stage);
  const wasCurrent = old === current;
  old.replaceWith(el);
  if (wasCurrent) setCurrent(el, false);
  if (focused && newTa) {
    const pos = oldTa.selectionStart;
    newTa.focus();
    try { newTa.setSelectionRange(pos, pos); } catch { /* not a text field */ }
  }
  return el;
}

// ---- 栏与计数 ----

function refreshCounts() {
  const all = cards().map(itemOf);
  for (const a of tabs.querySelectorAll('a[data-stage]')) {
    a.querySelector('.n').textContent = String(all.filter((x) => inStage(x, a.dataset.stage)).length);
  }
  const todo = all.filter((x) => inStage(x, 'todo')).length;
  document.title = (todo ? `(${todo}) ` : '') + '拍板台 · EDF 全军出击';
}

function applyFilter() {
  let shown = 0;
  for (const c of cards()) {
    c.hidden = !inStage(itemOf(c), stage);
    if (!c.hidden) shown++;
  }
  empty.classList.toggle('hide', shown > 0);
  empty.textContent = stage === 'todo' ? '没有待拍的了。' : '这一栏是空的。';
  refreshCounts();
}

function setStage(s, push) {
  stage = s;
  for (const a of tabs.querySelectorAll('a[data-stage]')) a.classList.toggle('on', a.dataset.stage === s);
  if (push) history.replaceState(null, '', '/decisions?stage=' + s);
  applyFilter();
  setCurrent(visibleCards()[0] || null, false);
}

tabs.append(...STAGES.map(([k, label]) => h('a', { href: '/decisions?stage=' + k, 'data-stage': k, class: k === stage ? 'on' : null }, label, ' ', h('span', { class: 'n' }, '0'))));
tabs.addEventListener('click', (e) => {
  const a = e.target.closest('a[data-stage]');
  if (!a || e.ctrlKey || e.metaKey || e.shiftKey || e.button !== 0) return;
  e.preventDefault();
  setStage(a.dataset.stage, true);
  window.scrollTo({ top: 0 });
});

// ---- 当前卡 ----

function setCurrent(c, scroll) {
  if (current) current.classList.remove('cur');
  current = c;
  if (!c) return;
  c.classList.add('cur');
  if (scroll) c.scrollIntoView({ block: 'nearest', behavior: 'smooth' });
}
function move(delta) {
  const vis = visibleCards();
  if (!vis.length) return;
  const i = current ? vis.indexOf(current) : -1;
  setCurrent(vis[Math.max(0, Math.min(vis.length - 1, i < 0 ? 0 : i + delta))], true);
}
list.addEventListener('focusin', (e) => { const c = e.target.closest('article.dcard'); if (c && c !== current) setCurrent(c, false); });
list.addEventListener('pointerdown', (e) => { const c = e.target.closest('article.dcard'); if (c && c !== current) setCurrent(c, false); });

// ---- 提交 ----

async function request(path, init) {
  const res = await fetch(path, { credentials: 'same-origin', ...init });
  if (res.status === 401) { location.href = '/login.html'; throw new Error('登录已过期'); }
  let data = {};
  try { data = await res.json(); } catch { /* not JSON */ }
  return { res, data };
}

function took(data) {
  if (data.sig) sig = data.sig;
}

function send(el, v, text) {
  if (!el || el.classList.contains('busy') || !el.querySelector('.dform')) return;
  const x = itemOf(el);
  const prev = x.value;
  el.classList.add('busy');
  request('/api/decisions/' + encodeURIComponent(x.id), {
    method: 'POST', headers: { 'content-type': 'application/json' }, body: JSON.stringify({ v, text: text || '', base: prev }),
  }).then(({ res, data }) => {
    if (res.status === 409 && data.item) {
      // 换上最新的卡（留言留在框里），说清是谁刚拍的，不覆盖。
      const now = swap(el, data.item);
      took(data);
      now.classList.add('fresh');
      applyFilter();
      if (!now.hidden) setCurrent(now, true);
      const why = data.error === 'decision_closed' ? ERRORS.decision_closed
        : `${data.item.verdict_by || '别人'} 刚改了这条的决定。你的决定没有提交${text ? '，留言还在框里' : ''}，看过后再拍`;
      throw Object.assign(new Error(why), { conflict: true });
    }
    if (!res.ok) throw new Error(ERRORS[data.error] || `提交失败（${data.error || res.status}）`);
    return data;
  }).then((data) => {
    const idx = visibleCards().indexOf(el);
    const leaves = !inStage(data.item, stage);
    const ta = el.querySelector('textarea');
    if (ta && text && ta.value === text) { ta.value = ''; drafts.drop(draftKey(x.id)); }
    const finish = () => {
      const now = swap(el, data.item);
      took(data);
      applyFilter();
      if (leaves) {
        const rest = visibleCards();
        setCurrent(rest[Math.min(idx, rest.length - 1)] || null, true);
      } else setCurrent(now, false);
    };
    if (leaves) { el.classList.add('leaving'); setTimeout(finish, 180); } else finish();
    if (v === 'note') toast('留言已发送');
    else if (prev !== v) {
      const label = v === 'clear' ? '已撤销决定' : `已定为「${(el.querySelector(`button[data-v="${CSS.escape(v)}"]`) || {}).firstChild?.textContent || v}」`;
      toast(label + (text ? '，留言已发送' : ''), { label: '撤销', fn: () => send(document.getElementById('d-' + x.id), prev || 'clear', '') });
    }
  }).catch((e) => {
    el.classList.remove('busy');
    err(e.message || '网络错误，没有提交成功');
  });
}

list.addEventListener('click', (e) => {
  const b = e.target.closest('button[data-v]');
  if (b) {
    const el = b.closest('article.dcard');
    const ta = el.querySelector('textarea');
    const text = ta ? ta.value : '';
    if (b.dataset.v === 'note' && !text.trim()) { if (ta) ta.focus(); toast(ERRORS.empty_note); return; }
    send(el, b.dataset.v, text);
    return;
  }
  const del = e.target.closest('button.dfdel');
  if (del) {
    e.preventDefault();
    const el = del.closest('article.dcard');
    const x = itemOf(el);
    const f = x.files.find((y) => String(y.n) === del.dataset.n);
    if (!f || !confirm(`删除附件「${f.name}」？`)) return;
    request(`/api/decisions/${encodeURIComponent(x.id)}/files/${f.n}`, { method: 'DELETE' }).then(({ res, data }) => {
      if (!res.ok) throw new Error(ERRORS[data.error] || `删除失败（${data.error || res.status}）`);
      took(data);
      swap(el, data.item);
      applyFilter();
      toast(`已删除 ${f.name}`);
    }).catch((e2) => err(e2.message));
  }
});

// ---- 附件上传（拖放 / 粘贴 / 选文件） ----

async function upload(el, files) {
  if (!el || !el.querySelector('.dupload')) { err('这条已结单，不能再传附件'); return; }
  if (el.classList.contains('busy')) return;
  const id = itemOf(el).id;
  const ok = files.filter((f) => {
    if (!UPLOAD_EXT.test(f.name)) { err(`${f.name}：${ERRORS.bad_file_type}`); return false; }
    if (f.size > UPLOAD_MAX) { err(`${f.name}：${ERRORS.file_too_large}`); return false; }
    return true;
  });
  if (!ok.length) return;
  el.classList.add('busy');
  toast(`正在上传 ${ok.length} 个文件…`);
  let last = null;
  try {
    for (const f of ok) {
      const fd = new FormData();
      fd.append('file', f, f.name);
      const { res, data } = await request(`/api/decisions/${encodeURIComponent(id)}/files`, { method: 'POST', body: fd });
      if (!res.ok) throw new Error(`${f.name}：${ERRORS[data.error] || `上传失败（${data.error || res.status}）`}`);
      last = data;
    }
    toast(`已上传 ${ok.length} 个文件`);
  } catch (e) {
    err(e.message || '网络错误，上传没有完成');
  }
  const now = document.getElementById('d-' + id) || el;
  now.classList.remove('busy');
  if (last && last.item) {
    took(last);
    setCurrent(swap(now, last.item), false);
    applyFilter();
  }
}

list.addEventListener('change', (e) => {
  const t = e.target;
  if (t.tagName !== 'INPUT' || t.type !== 'file' || !t.files.length) return;
  const files = [...t.files];
  t.value = '';
  upload(t.closest('article.dcard'), files);
});
const hasFiles = (e) => !!e.dataTransfer && [...e.dataTransfer.types].includes('Files');
let dragCard = null;
function setDrag(c) {
  if (dragCard === c) return;
  if (dragCard) dragCard.classList.remove('dragover');
  dragCard = c;
  if (c) c.classList.add('dragover');
}
document.addEventListener('dragover', (e) => {
  if (!hasFiles(e)) return;
  e.preventDefault();   // 整页接住，免得没落在卡上时浏览器直接打开文件
  const c = e.target.closest && e.target.closest('article.dcard');
  const can = c && c.querySelector('.dupload');
  e.dataTransfer.dropEffect = can ? 'copy' : 'none';
  setDrag(can ? c : null);
});
document.addEventListener('dragleave', (e) => { if (!e.relatedTarget || e.relatedTarget === document.documentElement) setDrag(null); });
document.addEventListener('drop', (e) => {
  if (!hasFiles(e)) return;
  e.preventDefault();
  const c = e.target.closest && e.target.closest('article.dcard');
  setDrag(null);
  if (!c) { toast('把文件拖到某一条卡片上'); return; }
  upload(c, [...e.dataTransfer.files]);
});
list.addEventListener('paste', (e) => {
  const files = e.clipboardData && e.clipboardData.files;
  if (!files || !files.length) return;
  e.preventDefault();
  upload(e.target.closest('article.dcard'), [...files]);
});

// 草稿：每次输入存进本浏览器，发出去才删。
list.addEventListener('input', (e) => {
  if (e.target.tagName !== 'TEXTAREA') return;
  grow(e.target);
  const id = itemOf(e.target.closest('article.dcard')).id;
  if (e.target.value.trim()) drafts.set(draftKey(id), { text: e.target.value });
  else drafts.drop(draftKey(id));
});

// ---- 键盘 ----

document.addEventListener('keydown', (e) => {
  const t = e.target;
  if (typing(e)) {
    if (t.tagName === 'TEXTAREA' && e.key === 'Enter' && (e.ctrlKey || e.metaKey)) {
      e.preventDefault();
      if (!t.value.trim()) { toast(ERRORS.empty_note); return; }
      send(t.closest('article.dcard'), 'note', t.value);
    } else if (e.key === 'Escape') {
      t.blur();
      const c = t.closest('article.dcard');
      if (c) c.focus({ preventScroll: true });
    }
    return;
  }
  if (e.ctrlKey || e.metaKey || e.altKey) return;
  const k = e.key.toLowerCase();
  if (k === 'j') { e.preventDefault(); move(1); return; }
  if (k === 'k') { e.preventDefault(); move(-1); return; }
  if (!current || current.hidden) { if ('123456xlnedycu'.includes(k)) move(0); return; }
  if (k === 'c') {
    const ta = current.querySelector('textarea');
    if (ta) { e.preventDefault(); ta.focus(); }
    return;
  }
  const b = current.querySelector(`button[data-key="${CSS.escape(k)}"]`);
  if (!b) return;
  e.preventDefault();
  const ta = current.querySelector('textarea');
  send(current, b.dataset.v, ta ? ta.value : '');
});

// ---- 同步 ----

function showSynced() {
  syncEl.textContent = '已同步 ' + new Date().toLocaleTimeString('zh-CN', { hour12: false, hour: '2-digit', minute: '2-digit' });
}

async function sync(first) {
  if (syncing || (!first && document.visibilityState !== 'visible')) return;
  syncing = true;
  try {
    const { res, data } = await request('/api/decisions?sig=' + encodeURIComponent(sig), { cache: 'no-store' });
    if (!res.ok) throw new Error(`同步失败（${data.error || res.status}）`);
    lastSync = Date.now();
    showSynced();
    if (data.same) return;
    sig = data.sig;
    const byId = new Map(cards().map((c) => [itemOf(c).id, c]));
    const prevTodo = cards().filter((c) => inStage(itemOf(c), 'todo')).length;
    let added = 0;
    data.items.forEach((x, i) => {
      const old = byId.get(x.id);
      let el;
      if (!old) {
        el = card(x);
        if (!first) { el.classList.add('fresh'); added++; }
      } else if (itemOf(old).v !== x.v && !old.classList.contains('busy')) {
        el = swap(old, x);
        el.classList.add('fresh');
      } else el = old;
      byId.delete(x.id);
      const at = list.children[i];
      if (at !== el) list.insertBefore(el, at || null);
    });
    for (const gone of byId.values()) { if (gone === current) current = null; gone.remove(); }
    applyFilter();
    const nowTodo = cards().filter((c) => inStage(itemOf(c), 'todo')).length;
    if (added) toast(`来了 ${added} 条新事项`);
    else if (!first && nowTodo > prevTodo) toast(`有 ${nowTodo - prevTodo} 条回到待拍`);
    if (first) {
      const hash = location.hash && document.getElementById(location.hash.slice(1));
      if (hash && hash.matches('article.dcard')) {
        if (hash.hidden) setStage('all', true);
        setCurrent(hash, true);
      }
    }
    if (!current) setCurrent(visibleCards()[0] || null, false);
  } catch (e) {
    syncEl.textContent = e.message;
  } finally {
    syncing = false;
  }
}

setInterval(() => sync(), SYNC_MS);
document.addEventListener('visibilitychange', () => { if (document.visibilityState === 'visible') sync(); });
window.addEventListener('focus', () => { if (Date.now() - lastSync > 3000) sync(); });
api('/api/missions').then((d) => { People.showMe(document.getElementById('me'), d.me); }).catch(() => {});
sync(true);
