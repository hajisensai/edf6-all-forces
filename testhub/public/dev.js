'use strict';
// 开发者反馈处理台（/dev，只给开发者），照 fushi 的 /dev 搬来：
//   - 列表：按处理状态分栏（带条数）、搜索（#编号 / 正文 / 提交人 / 测试项）、一行一条带徽标，翻页用 before；
//   - 详情（?id=N）：原文、附件、关联的拍板事项、时间线（回复 / 状态变化 / 私注 / 撤回），回复（可同时改状态）、
//     只改状态、写私注（提交者看不到），上一条 / 下一条；
//   - 地址栏 pushState，前进后退可用。
// 反馈正文、附件名、提交人都是玩家写的不可信数据：只进文本节点（ui.js h()），不当 HTML。

const STATUS = { open: '待处理', doing: '处理中', verify: '已修待确认', done: '已完成', closed: '不处理' };
const TABS = [['active', '未结案'], ['open', '待处理'], ['doing', '处理中'], ['verify', '已修待确认'], ['done', '已完成'], ['closed', '不处理'], ['all', '全部']];
const RESULTS = { pass: '修好了', fail: '还有问题', new: '新问题', info: '补充信息' };
const KIND = { reply: '回复', status: '改状态', note: '私注', withdraw: '撤回' };
const VERDICTS = { do: '做', choice: '选', skip: '不做', later: '以后', never: '永远不做', explain: '没看懂', mockup: '要设计图', delegate: '你定' };

const $ = (id) => document.getElementById(id);
const listView = $('listView');
const detailView = $('detailView');
const rows = $('rows');
const tabs = $('tabs');
const q = $('q');
let status = 'active';
let query = '';
let reports = [];
let more = null;

function fmtTime(ms) { return ms ? new Date(ms).toLocaleString('zh-CN', { hour12: false }).replace(/:\d\d$/, '') : ''; }
function fmtSize(n) { return n >= 1 << 20 ? `${(n / 1048576).toFixed(1)} MB` : `${Math.max(1, Math.round(n / 1024))} KB`; }
function showError(text) { $('error').textContent = text || ''; $('error').classList.toggle('hide', !text); }
const statusBadge = (s) => h('span', { class: 'badge h-' + s }, STATUS[s] || s);
const resultBadge = (r) => h('span', { class: 'badge r-' + r }, RESULTS[r] || r);

function readUrl() {
  const p = new URLSearchParams(location.search);
  const id = Number(p.get('id'));
  status = TABS.some(([k]) => k === p.get('status')) ? p.get('status') : 'active';
  query = p.get('q') || '';
  return Number.isSafeInteger(id) && id > 0 ? id : 0;
}
function listUrl() {
  const p = new URLSearchParams();
  if (status !== 'active') p.set('status', status);
  if (query) p.set('q', query);
  const s = p.toString();
  return '/dev' + (s ? '?' + s : '');
}
function go(url) { history.pushState(null, '', url); route(); }

// ---- 列表 ----

tabs.append(...TABS.map(([k, label]) => h('a', { href: '#', 'data-status': k }, label, ' ', h('span', { class: 'n' }, ''))));
tabs.addEventListener('click', (e) => {
  const a = e.target.closest('a[data-status]');
  if (!a) return;
  e.preventDefault();
  status = a.dataset.status;
  go(listUrl());
});
$('search').addEventListener('submit', (e) => { e.preventDefault(); query = q.value.trim(); go(listUrl()); });
$('clearQ').addEventListener('click', () => { query = ''; go(listUrl()); });
$('moreBtn').addEventListener('click', () => loadList(more));

function row(r) {
  const href = '/dev?id=' + r.id;
  return h('li', { class: 'fbRow' }, h('a', { href, 'data-id': r.id },
    h('span', { class: 'fbId' }, '#' + r.id),
    resultBadge(r.result), statusBadge(r.status),
    h('span', { class: 'fbCase' }, r.case_title || `测试项 ${r.case_id}`),
    h('span', { class: 'fbSnip' }, (r.snippet || '').replace(/\s+/g, ' ')),
    h('span', { class: 'fbMeta muted' }, People.chip(r.author), r.machine_id ? ` · 机器 ${r.machine_id.slice(0, 8)}` : '',
      r.version ? ` · ${r.version}` : '', r.source === 'exe' ? ' · 安装器' : '',
      r.files ? ` · 附件 ${r.files}` : '', r.messages ? ` · 消息 ${r.messages}` : '',
      ' · ', h('time', { title: fmtTime(r.at) }, ago(r.last_at || r.at)))));
}

async function loadList(before) {
  showError('');
  const p = new URLSearchParams({ status });
  if (query) p.set('q', query);
  if (before) p.set('before', before);
  try {
    const d = await api('/api/dev/reports?' + p);
    reports = before ? reports.concat(d.reports) : d.reports;
    more = d.more;
    for (const a of tabs.querySelectorAll('a[data-status]')) {
      a.classList.toggle('on', a.dataset.status === status);
      a.querySelector('.n').textContent = String(d.counts[a.dataset.status] ?? 0);
    }
    rows.replaceChildren(...reports.map(row));
    $('more').classList.toggle('hide', !more);
    $('empty').classList.toggle('hide', reports.length > 0);
    $('empty').textContent = query ? '没有搜到。' : '这一栏是空的。';
    document.title = (d.counts.open ? `(${d.counts.open}) ` : '') + '反馈处理台 · EDF 全军出击';
  } catch (e) {
    showError('载入失败：' + e.message);
  }
}

rows.addEventListener('click', (e) => {
  const a = e.target.closest('a[data-id]');
  if (!a || e.ctrlKey || e.metaKey || e.shiftKey || e.button !== 0) return;
  e.preventDefault();
  go('/dev?id=' + a.dataset.id);
});

// ---- 详情 ----

function statusSelect(current, withKeep) {
  return h('select', { 'aria-label': '处理状态' },
    withKeep ? h('option', { value: '' }, '状态不变') : null,
    Object.entries(STATUS).map(([k, label]) => h('option', { value: k, selected: !withKeep && k === current }, label)));
}

function timelineItem(m) {
  const who = m.kind === 'withdraw' ? '提交者' : People.chip(m.author);
  return h('li', { class: 'tl tl-' + m.kind },
    h('div', { class: 'tlHead' }, h('b', {}, who), ' ', h('span', { class: 'badge' }, KIND[m.kind] || m.kind),
      m.status ? [' → ', statusBadge(m.status)] : null, ' ', h('span', { class: 'muted' }, fmtTime(m.at))),
    m.body ? h('div', { class: 'body' }, m.body) : null);
}

function detail(d) {
  const r = d.report;
  const replyText = h('textarea', { rows: 3, maxlength: 4000, placeholder: '回复提交者（他在测试页能看到）', 'aria-label': '回复' });
  const replyStatus = statusSelect(r.status, true);
  const noteText = h('textarea', { rows: 2, maxlength: 4000, placeholder: '私注：只在这里看得到，提交者看不到', 'aria-label': '私注' });
  const onlyStatus = statusSelect(r.status, false);
  const key = 'edf6.reply.' + r.id;
  const saved = drafts.get(key);
  if (saved && saved.text) replyText.value = saved.text;
  replyText.addEventListener('input', () => {
    grow(replyText);
    if (replyText.value.trim()) drafts.set(key, { text: replyText.value }); else drafts.drop(key);
  });
  const post = async (path, data, done) => {
    try {
      await api(path, data);
      toast(done);
      openDetail(r.id, false);
    } catch (e) { toast(e.message, null, 'warn'); }
  };
  return [
    h('p', { class: 'row tools' },
      h('a', { href: listUrl(), class: 'btn small ghost', 'data-back': '1' }, '← 返回列表'),
      d.prev ? h('a', { href: '/dev?id=' + d.prev, class: 'btn small ghost', 'data-id': d.prev }, '上一条 #' + d.prev) : null,
      d.next ? h('a', { href: '/dev?id=' + d.next, class: 'btn small ghost', 'data-id': d.next }, '下一条 #' + d.next) : null),
    h('h2', {}, `#${r.id} `, resultBadge(r.result), ' ', statusBadge(r.status), ' ', r.case_title || `测试项 ${r.case_id}`),
    h('p', { class: 'muted' }, People.chip(r.author), ` · ${fmtTime(r.at)}`, r.version ? ` · 版本 ${r.version}` : '', r.source ? ` · 来源 ${r.source}` : ''),
    r.machine_id ? h('p', { class: 'muted' }, `机器 ID ${r.machine_id}`, r.client ? ` · ${r.client}` : '') : null,
    h('div', { class: 'body fbNote' }, r.note || '（没写正文）'),
    d.files.length ? h('p', {}, '附件：', d.files.map((f, i) => [i ? '、' : '', h('a', { href: '/file/' + f.id }, f.name), ` (${fmtSize(f.size)})`])) : null,
    d.decisions.length ? h('p', {}, '拍板台：', d.decisions.map((x, i) => [i ? '、' : '',
      h('a', { href: '/decisions?stage=all#d-' + x.id }, x.title),
      ` (${x.state === 'open' ? (x.verdict ? '已拍「' + (VERDICTS[x.verdict] || x.verdict) + '」' : '待拍') : x.state === 'done' ? '已结' : '撤回'})`])) : null,
    h('h3', {}, '时间线'),
    d.messages.length ? h('ol', { class: 'timeline' }, d.messages.map(timelineItem)) : h('p', { class: 'muted' }, '还没有回复。'),
    h('form', { class: 'fbForm', onsubmit: (e) => {
      e.preventDefault();
      const text = replyText.value.trim();
      if (!text) { replyText.focus(); return; }
      const data = { report_id: r.id, text };
      if (replyStatus.value) data.status = replyStatus.value;
      drafts.drop(key);
      post('/api/reply', data, '已回复');
    } }, h('b', {}, '回复'), replyText, h('div', { class: 'row' }, replyStatus, h('button', { class: 'btn small', type: 'submit' }, '发送回复'))),
    h('form', { class: 'fbForm', onsubmit: (e) => {
      e.preventDefault();
      if (onlyStatus.value === r.status) return;
      post('/api/report_status', { report_id: r.id, status: onlyStatus.value }, '状态已改为' + STATUS[onlyStatus.value]);
    } }, h('b', {}, '只改状态'), h('div', { class: 'row' }, onlyStatus, h('button', { class: 'btn small ghost', type: 'submit' }, '保存'))),
    h('form', { class: 'fbForm', onsubmit: (e) => {
      e.preventDefault();
      const text = noteText.value.trim();
      if (!text) { noteText.focus(); return; }
      post('/api/report_note', { report_id: r.id, text }, '私注已记下');
    } }, h('b', {}, '私注'), noteText, h('div', { class: 'row' }, h('button', { class: 'btn small ghost', type: 'submit' }, '记下'))),
  ];
}

async function openDetail(id, top) {
  showError('');
  try {
    const d = await api('/api/dev/reports/' + id);
    detailView.replaceChildren(...detail(d).filter(Boolean));
    document.title = `#${id} · 反馈处理台 · EDF 全军出击`;
    if (top) window.scrollTo({ top: 0 });
  } catch (e) {
    detailView.replaceChildren(h('p', {}, h('a', { href: listUrl(), 'data-back': '1' }, '← 返回列表')));
    showError(e.status === 404 ? `反馈 #${id} 不存在` : '载入失败：' + e.message);
  }
}

detailView.addEventListener('click', (e) => {
  const a = e.target.closest('a[data-id], a[data-back]');
  if (!a || e.ctrlKey || e.metaKey || e.shiftKey || e.button !== 0) return;
  e.preventDefault();
  go(a.dataset.back ? listUrl() : '/dev?id=' + a.dataset.id);
});

function route() {
  const id = readUrl();
  q.value = query;
  $('clearQ').classList.toggle('hide', !query);
  listView.classList.toggle('hide', !!id);
  detailView.classList.toggle('hide', !id);
  if (id) openDetail(id, true); else loadList(0);
}

window.addEventListener('popstate', route);
api('/api/missions').then((d) => { People.showMe($('me'), d.me); }).catch(() => {});
route();
