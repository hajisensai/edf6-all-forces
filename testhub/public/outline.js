'use strict';
// 剧情大纲 (/api/outline): a group's outlines (several per group, `book`), each one's world lines and their steps in the
// outline's text order, plus a separate timeline chart (its own rows and cards, tied to no step). It says what happens;
// 关卡策划 (/story.html) says how each mission plays it, and every step lists the missions written for it.
// Anyone reads; the group's members edit in place (编辑 mode): typing changes the outline at once and goes into a draft
// in this browser, so a closed tab loses nothing; 保存 / Ctrl+S sends the whole outline with the version it was made
// from. When someone saved meanwhile, their changes and mine are merged item by item (outline-versions.js) and only
// what we both changed is put to the user. Every save is a version in the history (历史版本): who, when, an optional
// note, what changed; an old version can be restored (it is saved again as the newest). Every change can be undone
// (Ctrl+Z outside a text box, or the 撤销 buttons). Players' text only goes into text nodes (ui.js h()).

const $ = (id) => document.getElementById(id);
const { t, content } = DocLang;
const countEn = (n, singular, plural = singular + 's') => `${n} ${n === 1 ? singular : plural}`;
const outlineName = (title, id) => title ? content(title) : t(`大纲 ${id}`, `Outline ${id}`);
const EMPTY = { title: '', lanes: [] };
const TONES = { edf: t('绿', 'Green'), hazard: t('橙', 'Orange'), violet: t('紫', 'Purple') };
const STATUS = { planned: t('构思中', 'Planning'), writing: t('制作中', 'In production'), testing: t('待测试', 'Awaiting testing'), done: t('已完成', 'Complete') };
const params = new URLSearchParams(location.search);
let state = null;        // the last /api/outline answer
let data = structuredClone(EMPTY);   // the outline shown / being edited
let base = JSON.stringify(EMPTY);    // what the server has (to tell whether there are changes)
let version = 0;         // the server version the edits started from
let origin = base;       // that version's outline (JSON): what a merge compares both sides with
let historyOpen = false; // the version history panel is shown
let historyRows = null;  // its list (/api/outline/history), null = not loaded
let group = params.get('group');
let book = Number(params.get('book')) || null;   // the outline shown; 0 = a new one not saved yet
let editing = false;
let busy = false;
let missions = [];       // the group's missions (/api/story), in campaign order
let designs = [];        // the group's 设定集 entries (/api/design)
let openStep = null;     // the step whose form is open (editing)
let problem = null;      // {kind: 'conflict' | 'error', text}
let offer = null;        // a draft found for this outline: {data, version, at}
let typed = null;        // the field whose typing already took an undo snapshot
let drag = null;         // the step being dragged: {lane, step}
const past = [];
const future = [];
let firstLoad = true;

const uid = () => 'x' + Math.random().toString(36).slice(2, 10);
const laneOf = (id) => data.lanes.find((l) => l.id === id);
const dirty = () => JSON.stringify(data) !== base;
const draftKey = () => `edf6.outline.${group ?? ''}.${book || 0}`;
const when = (ms) => new Date(ms).toLocaleString(t('zh-CN', 'en-US'), { hour12: false });
const savedSteps = () => new Set(JSON.parse(base).lanes.flatMap((l) => l.steps.map((s) => s.id)));

function error(text) {
  $('error').textContent = text;
  $('error').classList.toggle('hide', !text);
}

// ---- changes, undo, drafts ----

function snapshot() {
  past.push(JSON.stringify(data));
  if (past.length > 100) past.shift();
  future.length = 0;
}

function stash() {
  if (!state?.editable) return;
  if (dirty()) drafts.set(draftKey(), { data, version, origin });
  else drafts.drop(draftKey());
}

// A change to the outline's shape: undoable, kept as a draft, drawn again.
function change(fn) {
  snapshot();
  fn();
  tidyTimeline();
  typed = null;
  stash();
  render();
}

// Typing into a field: one undo step per field until another field is typed in.
function edited(id, fn) {
  if (typed !== id) { snapshot(); typed = id; }
  fn();
  stash();
  status();
}

function undo() {
  if (!past.length) return toast(t('没有可以撤销的改动', 'Nothing to undo'));
  future.push(JSON.stringify(data));
  data = JSON.parse(past.pop());
  typed = null;
  stash();
  render();
}

function redo() {
  if (!future.length) return toast(t('没有可以重做的改动', 'Nothing to redo'));
  past.push(JSON.stringify(data));
  data = JSON.parse(future.pop());
  typed = null;
  stash();
  render();
}

// ---- rendering ----

// Columns of lines: a line that follows others sits one column right of the deepest of them.
function columns() {
  const depth = new Map();
  const d = (l, seen) => {
    if (depth.has(l.id)) return depth.get(l.id);
    if (seen.has(l.id)) return 0;
    seen.add(l.id);
    const parents = (l.after || []).map(laneOf).filter(Boolean);
    const v = parents.length ? 1 + Math.max(...parents.map((p) => d(p, seen))) : 0;
    depth.set(l.id, v);
    return v;
  };
  const out = [];
  for (const l of data.lanes) (out[d(l, new Set())] ||= []).push(l);
  return out.filter(Boolean);
}

// The world lines in reading order: the columns of the map, read left to right.
const flow = () => columns().flat();

function missionsOf(stepId) {
  return book ? missions.filter((m) => m.book === book && m.step === stepId) : [];
}

function status() {
  const canEdit = !!state?.editable;
  const d = dirty();
  $('save').classList.toggle('hide', !editing && !d);
  $('save').disabled = !d || busy;
  $('saveNote').classList.toggle('hide', !d || !book);
  $('historyBtn').classList.toggle('hide', !state?.me || !book);
  $('undo').disabled = !past.length;
  $('redo').disabled = !future.length;
  $('saved').classList.toggle('bad', d);
  $('saved').textContent = busy ? t('保存中…', 'Saving…') : d ? (drafts.ok ? t('有改动还没保存 · 草稿已存在本机 · Ctrl+S 保存', 'Unsaved changes · Local draft saved · Ctrl+S to save') : t('有改动还没保存 · Ctrl+S 保存', 'Unsaved changes · Ctrl+S to save'))
    : state?.updated_at ? (state.author ? t(`创建者：${People.name(state.author)} · `, `Created by ${People.name(state.author)} · `) : '') + t(`第 ${state.version} 版 · 最后由 ${People.name(state.updated_by)} 于 ${when(state.updated_at)} 保存`, `Version ${state.version} · Last saved by ${People.name(state.updated_by)} on ${when(state.updated_at)}`) : '';
  $('edit').classList.toggle('hide', !canEdit);
}

function render() {
  keepFocus(() => {
    const canEdit = !!state?.editable;
    if (!canEdit) editing = false;
    $('title').textContent = book || data.title ? outlineName(data.title, book) : t('新大纲', 'New outline');
    $('title').classList.toggle('hide', editing);
    $('titleInput').classList.toggle('hide', !editing);
    if (document.activeElement !== $('titleInput')) $('titleInput').value = data.title || '';
    for (const id of ['addLane', 'undo', 'redo']) $(id).classList.toggle('hide', !editing);
    $('removeBook').classList.toggle('hide', !editing || !book || !state?.member);
    $('badges').replaceChildren(...fill(state?.main ? h('span', { class: 'badge olMain' }, t('主大纲', 'Main outline')) : null,
      state?.open ? h('span', { class: 'badge', title: t('有账号的人都能编辑，不限组', 'Anyone signed in can edit, regardless of group') }, t('所有账号可编辑', 'Open to all editors')) : null));
    $('who').textContent = state?.open ? t('登录的账号都能改', 'Anyone signed in can edit') : t('同组成员都能改', 'Group members can edit');
    $('removeBook').disabled = busy;
    $('newBook').disabled = busy;
    $('edit').textContent = editing ? t('完成编辑', 'Finish editing') : t('编辑', 'Edit');
    $('edit').setAttribute('aria-pressed', String(editing));
    $('edit').disabled = busy;
    $('hint').classList.toggle('hide', !editing);
    status();
    renderOffer();
    renderProblem();
    renderTimeline();
    renderHistory();
    if (!data.lanes.length) {
      $('board').replaceChildren(h('div', { class: 'stEmpty' }, h('p', { class: 'muted' }, group == null ? t('还没有哪个组写了剧情大纲。', 'No groups have written an outline yet.')
        : !canEdit ? t('这个组还没有剧情大纲。', 'This group has no story outlines yet.')
          : editing ? t('先在上面填大纲名称，再点「＋ 新世界线」开始。', 'Enter an outline title above, then select + World line to begin.') : t('这份大纲还是空的。', 'This outline is empty.')),
      canEdit && !editing ? h('button', { type: 'button', class: 'btn', onclick: () => { editing = true; render(); } }, t('开始编辑', 'Start editing')) : null,
      editing ? h('button', { type: 'button', class: 'btn', onclick: addLane }, t('＋ 新世界线', '+ World line')) : null));
      return;
    }
    // One line, top to bottom, in the outline's text order (the order 复制为文字 writes): a world line that follows
    // others comes after them, and each line's steps run on below its heading.
    $('board').replaceChildren(h('div', { class: 'olBoard' + (editing ? ' editing' : '') }, flow().map(renderLane)));
  });
}

// replaceChildren() takes nodes only: drop the empty parts, flatten the lists.
const fill = (...kids) => kids.flat(Infinity).filter((k) => k != null && k !== false);

function renderOffer() {
  const box = $('draftBar');
  if (!offer || !state?.editable) { box.classList.add('hide'); box.replaceChildren(); return; }
  box.classList.remove('hide');
  box.replaceChildren(...fill(h('span', {}, t(`本机有这份大纲没保存的改动（${ago(offer.at)}）。`, `An unsaved draft is available on this device (${ago(offer.at)}).`)),
    offer.version !== version ? h('span', { class: 'bad' }, t('之后别人又保存过它，恢复后保存时会先问你怎么处理。', 'Someone saved a newer version. If you restore this draft, you can resolve the conflict when you save.')) : null,
    h('button', { type: 'button', class: 'btn small', onclick: () => {
      snapshot();
      data = offer.data;
      version = offer.version;
      // A draft kept before merging existed has no origin: then the current version stands in for it.
      if (offer.origin) origin = offer.origin;
      offer = null;
      editing = true;
      stash();
      render();
      toast(t('已恢复草稿，继续编辑', 'Draft restored. You can continue editing.'));
    } }, t('恢复并继续编辑', 'Restore and continue editing')),
    h('button', { type: 'button', class: 'btn ghost small', onclick: () => { drafts.drop(draftKey()); offer = null; render(); toast(t('已丢弃草稿', 'Draft discarded')); } }, t('丢弃', 'Discard'))));
}

function renderProblem() {
  const box = $('problem');
  box.classList.toggle('hide', !problem);
  if (!problem) { box.replaceChildren(); return; }
  box.className = 'stProblem ' + problem.kind;
  const btn = (text, fn, main = false) => h('button', { type: 'button', class: main ? 'btn small' : 'btn ghost small', onclick: fn }, text);
  box.replaceChildren(...fill(h('span', {}, problem.text),
    problem.kind === 'conflict' ? [
      problem.list?.length ? h('ul', { class: 'olConflicts' }, problem.list.map((c) => h('li', {}, conflictText(c)))) : null,
      btn(t('保存合并结果', 'Save the merged outline'), save, true),
      problem.prefer === 'mine' ? btn(t('冲突处改用对方的', 'Use theirs where we both changed'), () => remerge('theirs')) : btn(t('冲突处改回我的', 'Use mine where we both changed'), () => remerge('mine')),
      btn(t('放弃我的改动', 'Discard my changes'), discardMine), btn(t('复制我的为文字', 'Copy my draft as text'), copyOutline)]
      : problem.kind === 'gone' ? btn(t('复制我的为文字', 'Copy my draft as text'), copyOutline) : btn(t('重试', 'Retry'), save, true),
    h('button', { type: 'button', class: 'toastX', 'aria-label': t('关闭', 'Close'), onclick: () => { problem = null; renderProblem(); } }, '×')));
}

// ---- the timeline ----
// Its own chart, apart from the world lines and steps below (changing one never changes the other): time runs left to
// right through its periods, one row per track, each card in the period it happens in (cards with no period sit in a
// 「未定时间」 column). Whoever may edit the outline edits it right here, without 编辑 mode: ＋ 新的一行 / ＋ 时间段,
// drag a card to another period or row, drag a row's ⠿ onto another row to swap them, click a card to edit it in the side
// panel, ＋ in a cell adds a card there. Changes go through change() like every other edit (undo, draft, 保存), and are
// saved with the outline (and kept in its version history).

const TL_EMPTY = { eras: [], rows: [] };
const tl = () => data.timeline || TL_EMPTY;
const tlw = () => (data.timeline ||= { eras: [], rows: [] });   // for writing, inside change()
const eraOf = (id) => tl().eras.find((e) => e.id === id);
const rowOf = (id) => tl().rows.find((r) => r.id === id);
const canEdit = () => !!state?.editable;
let tlOpen = null;       // the card open in the side panel
let tlDrag = null;       // the card being dragged: {row, card}
let tlRowDrag = null;    // the row being dragged (by its ⠿)
let tlSizer = null;      // redraws the joining lines when the grid changes size

// An emptied timeline is not stored (the server drops it): drop it here too, or it would look like an unsaved change.
function tidyTimeline() {
  if (data.timeline && !data.timeline.eras.length && !data.timeline.rows.length) delete data.timeline;
}

// Where a period is on the axis; no period (or one deleted) = after all of them.
function eraRank(id) {
  const i = tl().eras.findIndex((e) => e.id === id);
  return i < 0 ? Infinity : i;
}

function renderTimeline() {
  const can = canEdit();
  const { eras, rows } = tl();
  const show = rows.length > 0 || eras.length > 0 || can;
  $('timeBox').classList.toggle('hide', !show);
  tlSizer?.disconnect();
  if (!show) { renderDrawer(); return; }
  const known = new Set(eras.map((e) => e.id));
  const loose = rows.reduce((n, r) => n + r.cards.filter((c) => !known.has(c.era)).length, 0);
  const cols = [...eras.map((e) => ({ id: e.id, era: e })), ...(loose || !eras.length ? [{ id: '' }] : [])];
  const cards = rows.reduce((n, r) => n + r.cards.length, 0);
  const grid = h('div', { class: 'tl' + (can ? ' can' : ''), role: 'grid', 'aria-label': t('时间线', 'Timeline') },
    h('div', { class: 'tlCorner' }, h('span', {}, t('行', 'Row')), h('span', { class: 'tlAxis' }, t('时间 →', 'Time →'))),
    cols.map((c, i) => eraHead(c, i)),
    can ? h('div', { class: 'tlHead tlHeadAdd' }, h('button', { type: 'button', class: 'tlAddEra', onclick: addEra, disabled: eras.length >= 30 || busy }, t('＋ 时间段', '+ Period'))) : null,
    rows.map((r) => h('div', { class: 'tlRow', role: 'row', 'data-row': r.id },
      rowHead(r, can),
      cols.map((c, i) => cell(r, c, known, i)),
      can ? h('div', { class: 'tlCell tlPad' }) : null)),
    can ? h('div', { class: 'tlAddRowBar' }, h('button', { type: 'button', class: 'tlAddEra', onclick: addRow, disabled: rows.length >= 30 || busy }, t('＋ 新的一行', '+ Row'))) : null);
  // Set through the CSSOM: the site's CSP (style-src 'self') drops style="" attributes.
  grid.style.gridTemplateColumns = `176px repeat(${cols.length}, minmax(220px, 1fr))${can ? ' 132px' : ''}`;
  grid.style.width = `max(100%, ${176 + cols.length * 220 + (can ? 132 : 0)}px)`;
  // The scroll box stays (only its grid is swapped) and keeps where it was scrolled to: a drop or an edit re-renders
  // the grid, and the view must not jump back to the top-left.
  let wrapBox = $('timeline').querySelector(':scope > .tlWrap');
  const at = wrapBox ? [wrapBox.scrollLeft, wrapBox.scrollTop] : null;
  if (!wrapBox) $('timeline').replaceChildren(wrapBox = h('div', { class: 'tlWrap' }));
  wrapBox.replaceChildren(grid);
  if (at) [wrapBox.scrollLeft, wrapBox.scrollTop] = at;
  $('timeInfo').textContent = t(`${rows.length} 行 · ${eras.length} 个时间段 · ${cards} 张卡片`,
    `${countEn(rows.length, 'row')} · ${countEn(eras.length, 'period')} · ${countEn(cards, 'card')}`)
    + (loose ? t(`（${loose} 张还没定时间）`, ` (${loose} unscheduled)`) : '');
  $('timeHelp').textContent = can
    ? t('时间线独立于下面的大纲，改这里不影响大纲 · 「＋ 新的一行」「＋ 时间段」搭框架 · 格子里的 ＋ 加卡片 · 拖卡片换位置 · 拖行名左边的 ⠿ 到另一行交换两行 · 点卡片在右侧编辑 · 改完 Ctrl+S 保存',
      'The timeline is separate from the outline below. Add rows and periods, + in a cell adds a card, drag cards to move them, drag a row\'s ⠿ onto another row to swap them, click a card to edit it. Press Ctrl+S to save.')
    : t('时间线独立于下面的大纲。点卡片看全文。', 'The timeline is separate from the outline below. Select a card to read it.');
  if (can) rowDrop(grid);
  tlSizer = new ResizeObserver(() => drawLinks(grid));
  tlSizer.observe(grid);
  renderDrawer();
}

// A row's name cell: for editors the name is typed in place, ⠿ drags the whole row (or Alt+↑/↓ in the name), the
// colour button cycles the row's colour and × deletes the row with its cards (undoable).
function rowHead(r, can) {
  const n = r.cards.length;
  const info = h('span', { class: 'tlLaneInfo' }, t(`${n} 张`, countEn(n, 'card')));
  if (!can) return h('div', { class: 'tlLane', 'data-tone': r.tone || 'edf', 'data-row': r.id }, h('span', { class: 'tlLaneName' }, content(r.name)), info);
  const ri = tl().rows.indexOf(r);
  const name = h('input', { type: 'text', id: `tlr-${r.id}`, class: 'tlEraInput', maxlength: 40, value: r.name, autocomplete: 'off', 'aria-label': t(`第 ${ri + 1} 行的名称`, `Name of row ${ri + 1}`) });
  name.addEventListener('input', () => edited(name.id, () => { r.name = name.value; }));
  name.addEventListener('change', () => { if (!r.name.trim()) { r.name = '（未命名）'; stash(); } render(); });
  name.addEventListener('keydown', (e) => {
    if (e.key === 'Enter') { name.blur(); return; }
    const to = { ArrowUp: ri - 1, ArrowDown: ri + 1 }[e.key];
    if (!e.altKey || to == null) return;
    e.preventDefault();
    moveRow(r, to);
  });
  const grip = h('span', { class: 'tlGrip', draggable: 'true', title: t('拖到另一行，两行交换位置（或在名称里按 Alt+↑/↓）', 'Drag onto another row to swap them (or Alt+↑/↓ in the name)'), 'aria-hidden': 'true' }, '⠿');
  const tones = Object.keys(TONES);
  const el = h('div', { class: 'tlLane', 'data-tone': r.tone || 'edf', 'data-row': r.id }, grip, name,
    h('span', { class: 'row tight' }, info,
      h('button', { type: 'button', class: 'tlIcon tlTone', title: t('换颜色', 'Change color'), 'aria-label': t(`换「${r.name}」的颜色`, `Change the color of “${content(r.name)}”`), disabled: busy,
        onclick: () => change(() => { r.tone = tones[(tones.indexOf(r.tone || 'edf') + 1) % tones.length]; }) }, '●'),
      h('button', { type: 'button', class: 'tlIcon danger', title: t('删除这一行', 'Delete this row'), 'aria-label': t(`删除「${r.name}」这一行`, `Delete row “${content(r.name)}”`), disabled: busy, onclick: () => removeRow(r) }, '×')));
  grip.addEventListener('dragstart', (e) => {
    tlRowDrag = r;
    e.dataTransfer.effectAllowed = 'move';
    e.dataTransfer.setData('text/plain', r.id);
    e.dataTransfer.setDragImage(el, 16, 16);
    requestAnimationFrame(() => el.classList.add('dragging'));
    document.body.classList.add('tlDragging');
  });
  grip.addEventListener('dragend', tlEnd);
  return el;
}

// A row can land anywhere on another row, including a card or an empty period.
function rowDrop(grid) {
  const clear = () => grid.querySelector('.rowTarget')?.classList.remove('rowTarget');
  grid.addEventListener('dragover', (e) => {
    if (!tlRowDrag) return;
    const row = e.target.closest('.tlRow');
    clear();
    if (!row || row.dataset.row === tlRowDrag.id) return;
    e.preventDefault();
    e.dataTransfer.dropEffect = 'move';
    row.classList.add('rowTarget');
  });
  grid.addEventListener('dragleave', (e) => { if (!grid.contains(e.relatedTarget)) clear(); });
  grid.addEventListener('drop', (e) => {
    if (!tlRowDrag) return;
    e.preventDefault();
    const r = tlRowDrag;
    const on = rowOf(e.target.closest('.tlRow')?.dataset.row);
    tlEnd();
    if (on) moveRow(r, tl().rows.indexOf(on));
  });
}

function moveRow(r, to) {
  const rows = tl().rows;
  const from = rows.indexOf(r);
  if (!canEdit() || busy || from < 0 || to < 0 || to >= rows.length || to === from) return;
  change(() => swap(tlw().rows, from, to - from));
  $(`tlr-${r.id}`)?.focus({ preventScroll: true });
  const k = document.querySelector(`.tlLane[data-row="${CSS.escape(r.id)}"]`);
  if (k) flash(k);
  toast(t(`「${r.name}」移到了第 ${to + 1} 行`, `Moved “${content(r.name)}” to row ${to + 1}`), { label: t('撤销', 'Undo'), fn: undo });
}

function eraHead(c, i) {
  if (!c.era) return h('div', { class: 'tlHead loose' }, h('span', { class: 'tlEraName' }, t('未定时间', 'Unscheduled')));
  const e = c.era;
  const displayName = content(e.name);
  if (!canEdit()) return h('div', { class: 'tlHead' }, h('span', { class: 'tlEraNo' }, i + 1), h('span', { class: 'tlEraName', title: displayName }, displayName));
  const n = tl().eras.length;
  const name = h('input', { type: 'text', id: `era-${e.id}`, class: 'tlEraInput', maxlength: 40, value: e.name, autocomplete: 'off', 'aria-label': t(`第 ${i + 1} 个时间段的名称`, `Name of period ${i + 1}`) });
  name.addEventListener('input', () => edited(name.id, () => { e.name = name.value; }));
  name.addEventListener('change', () => { if (!e.name.trim()) { e.name = '（未命名）'; stash(); } render(); });
  name.addEventListener('keydown', (ev) => { if (ev.key === 'Enter') name.blur(); });
  // Present the localized heading until the author chooses to edit the source.
  const heading = displayName === e.name ? name : h('button', { type: 'button', id: name.id, class: 'tlLaneName', title: t('编辑原文', 'Edit original name'),
    onclick: () => { heading.replaceWith(name); name.focus(); name.select(); } }, displayName);
  if (heading !== name) name.addEventListener('blur', () => { if (name.isConnected) name.replaceWith(heading); });
  return h('div', { class: 'tlHead' }, h('span', { class: 'tlEraNo' }, i + 1), heading,
    h('span', { class: 'tlEraTools' },
      h('button', { type: 'button', class: 'tlIcon', title: t('往前移', 'Move earlier'), 'aria-label': t(`把「${e.name}」往前移`, `Move “${displayName}” earlier`), disabled: i === 0 || busy, onclick: () => change(() => swap(tlw().eras, i, -1)) }, '‹'),
      h('button', { type: 'button', class: 'tlIcon', title: t('往后移', 'Move later'), 'aria-label': t(`把「${e.name}」往后移`, `Move “${displayName}” later`), disabled: i === n - 1 || busy, onclick: () => change(() => swap(tlw().eras, i, 1)) }, '›'),
      h('button', { type: 'button', class: 'tlIcon danger', title: t('删除这个时间段', 'Delete this period'), 'aria-label': t(`删除时间段「${e.name}」`, `Delete period “${displayName}”`), disabled: busy, onclick: () => removeEra(e) }, '×')));
}

function cell(r, c, known, col) {
  const cards = r.cards.filter((k) => (known.has(k.era) ? k.era : '') === c.id);
  const el = h('div', { class: 'tlCell' + (col % 2 ? ' alt' : ''), role: 'gridcell' }, cards.map((k) => card(r, k)));
  if (!canEdit()) return el;
  el.append(h('button', { type: 'button', class: 'tlNew', title: t('在这里加一张卡片', 'Add a card here'), 'aria-label': t(`在「${r.name}」的${c.era ? `「${c.era.name}」` : '未定时间'}加一张卡片`,
    `Add a card to “${content(r.name)}”, ${c.era ? content(c.era.name) : 'Unscheduled'}`),
    disabled: busy, onclick: () => addCardAt(r, c.id) }, '＋'));
  const clear = () => { el.classList.remove('over'); for (const k of el.querySelectorAll('.dropBefore')) k.classList.remove('dropBefore'); };
  // The card the drop goes in front of: the first one whose middle is below the pointer (none = after them all).
  const before = (y) => [...el.querySelectorAll('.tlCard:not(.dragging)')].find((k) => y < k.getBoundingClientRect().top + k.offsetHeight / 2);
  el.addEventListener('dragover', (e) => {
    if (!tlDrag) return;
    e.preventDefault();
    e.dataTransfer.dropEffect = 'move';
    clear();
    el.classList.add('over');
    before(e.clientY)?.classList.add('dropBefore');
  });
  el.addEventListener('dragleave', (e) => { if (!el.contains(e.relatedTarget)) clear(); });
  el.addEventListener('drop', (e) => {
    if (!tlDrag) return;
    e.preventDefault();
    const k = before(e.clientY);
    const d = tlDrag;
    tlEnd();
    placeCard(d, r, c.id, k ? r.cards.find((x) => `tl-${x.id}` === k.id) : null);
  });
  return el;
}

function card(r, k) {
  const i = r.cards.indexOf(k);
  const can = canEdit();
  const el = h('div', { class: 'tlCard' + (tlOpen === k.id ? ' open' : ''), id: `tl-${k.id}`, 'data-tone': k.tone || r.tone || 'edf', tabindex: 0, role: 'button',
    draggable: can ? 'true' : null, 'aria-label': t(`${r.name} 第 ${i + 1} 张：${k.title}` + (can ? '，编辑（可拖动）' : '，看全文'),
      `${content(r.name)}, card ${i + 1}: ${content(k.title)}. ${can ? 'Click to edit or drag to move.' : 'Read it.'}`) },
  h('div', { class: 'tlCardTop' }, h('span', { class: 'tlNo' }, `#${i + 1}`), k.tag ? h('span', { class: 'tlTag' }, content(k.tag)) : null),
  h('div', { class: 'tlTitle' }, content(k.title)),
  k.body ? h('div', { class: 'tlBody' }, content(k.body)) : null);
  el.addEventListener('click', () => openCard(k.id));
  el.addEventListener('keydown', (e) => {
    if (e.key === 'Enter' || e.key === ' ') { e.preventDefault(); openCard(k.id); }
    else if (e.key === 'Delete' && can) { e.preventDefault(); removeCard(r, k); }
  });
  if (can) {
    el.addEventListener('dragstart', (e) => {
      tlDrag = { row: r, card: k };
      e.dataTransfer.effectAllowed = 'move';
      e.dataTransfer.setData('text/plain', k.id);
      requestAnimationFrame(() => el.classList.add('dragging'));
      document.body.classList.add('tlDragging');
    });
    el.addEventListener('dragend', tlEnd);
  }
  return el;
}

function tlEnd() {
  tlDrag = null;
  tlRowDrag = null;
  document.body.classList.remove('tlDragging');
  for (const k of document.querySelectorAll('.tl .over, .tl .dropBefore, .tl .dragging, .tl .rowTarget')) k.classList.remove('over', 'dropBefore', 'dragging', 'rowTarget');
}

// A dragged card dropped in row `to`, period `eraId` ('' = none): in front of `before`, or else after the row's last
// card that is not later in time, so a row's cards stay in time order.
function placeCard(d, to, eraId, before) {
  const from = d.row, k = d.card;
  if (before === k || !from.cards.includes(k)) return;
  if (from === to && (k.era || '') === eraId && !before && from.cards.filter((x) => (x.era || '') === eraId).at(-1) === k) return;
  change(() => {
    from.cards.splice(from.cards.indexOf(k), 1);
    if (eraId) k.era = eraId; else delete k.era;
    let at = 0;
    if (before) at = to.cards.indexOf(before);
    else to.cards.forEach((x, j) => { if (eraRank(x.era) <= eraRank(eraId)) at = j + 1; });
    to.cards.splice(at, 0, k);
  });
  $(`tl-${k.id}`)?.focus({ preventScroll: true });
  flash($(`tl-${k.id}`));
  const periodName = eraOf(eraId)?.name;
  toast(t(`「${k.title}」移到了「${to.name}」· ${periodName || '未定时间'}`,
    `Moved “${content(k.title)}” to “${content(to.name)}” · ${periodName ? content(periodName) : 'Unscheduled'}`), { label: t('撤销', 'Undo'), fn: undo });
}

function addCardAt(r, eraId) {
  const k = { id: uid(), tag: '', title: '新卡片', body: '', ...(eraId ? { era: eraId } : {}) };
  let at = 0;
  r.cards.forEach((x, j) => { if (eraRank(x.era) <= eraRank(eraId)) at = j + 1; });
  change(() => r.cards.splice(at, 0, k));
  openCard(k.id);
  $(`tc-title-${k.id}`)?.select();
}

function addRow() {
  const r = { id: uid(), name: '新的一行', tone: 'edf', cards: [] };
  change(() => tlw().rows.push(r));
  const input = $(`tlr-${r.id}`);
  input?.focus();
  input?.select();
}

function removeRow(r) {
  change(() => {
    const rows = tlw().rows;
    rows.splice(rows.indexOf(r), 1);
    if (r.cards.some((k) => k.id === tlOpen)) tlOpen = null;
  });
  toast(t(`已删除「${r.name}」这一行和它的 ${r.cards.length} 张卡片`, `Deleted row “${content(r.name)}” and its ${countEn(r.cards.length, 'card')}.`), { label: t('撤销', 'Undo'), fn: undo }, r.cards.length ? 'warn' : '');
}

function removeCard(r, k) {
  change(() => { r.cards.splice(r.cards.indexOf(k), 1); if (tlOpen === k.id) tlOpen = null; });
  toast(t(`已删除「${k.title}」`, `Deleted “${content(k.title)}”.`), { label: t('撤销', 'Undo'), fn: undo });
}

function openCard(id) {
  tlOpen = id;
  openStep = null;
  typed = null;
  render();
  if (canEdit()) $(`tc-title-${id}`)?.focus();
  else $('tlDrawer')?.querySelector('button')?.focus();
}

function closeDrawer() {
  const id = tlOpen;
  tlOpen = null;
  typed = null;
  render();
  $(`tl-${id}`)?.focus({ preventScroll: true });
}

// The side panel for the card clicked on the timeline: its form for editors, its full text for readers.
function renderDrawer() {
  let box = $('tlDrawer');
  const r = tlOpen ? tl().rows.find((x) => x.cards.some((k) => k.id === tlOpen)) : null;
  if (!r) { tlOpen = null; box?.remove(); return; }
  const k = r.cards.find((x) => x.id === tlOpen);
  const i = r.cards.indexOf(k);
  if (!box) {
    document.body.append(box = h('aside', { id: 'tlDrawer', class: 'tlDrawer', 'aria-label': t('时间线卡片', 'Timeline card') }));
    box.addEventListener('keydown', (e) => { if (e.key === 'Escape') { e.preventDefault(); closeDrawer(); } });
  }
  box.dataset.tone = k.tone || r.tone || 'edf';
  box.replaceChildren(
    h('div', { class: 'tlDrawerHead' }, h('div', {}, h('div', { class: 'tlDrawerLane' }, content(r.name)), h('div', { class: 'tlDrawerNo' }, t(`第 ${i + 1} 张`, `Card ${i + 1}`) + ' · ' + (eraOf(k.era) ? content(eraOf(k.era).name) : t('未定时间', 'Unscheduled')))),
      h('button', { type: 'button', class: 'tlIcon big', 'aria-label': t('关闭', 'Close'), title: t('关闭（Esc）', 'Close (Esc)'), onclick: closeDrawer }, '×')),
    canEdit() ? cardEditor(r, k) : h('div', { class: 'olCard' }, h('h3', {}, content(k.title), k.tag ? h('span', { class: 'olTag' }, content(k.tag)) : null),
      k.body ? h('p', {}, content(k.body)) : h('p', { class: 'muted' }, t('（没有内容）', '(No text)'))));
}

function cardEditor(r, k) {
  const field = (input, label) => h('div', { class: 'stField' }, h('label', { for: input.id }, label), input);
  const title = h('input', { type: 'text', id: `tc-title-${k.id}`, maxlength: 80, value: k.title, autocomplete: 'off' });
  title.addEventListener('input', () => edited(title.id, () => { k.title = title.value; }));
  const tag = h('input', { type: 'text', id: `tc-tag-${k.id}`, maxlength: 20, value: k.tag || '', placeholder: t('比如「关卡」「演出」', 'For example: Mission, Cutscene'), autocomplete: 'off' });
  tag.addEventListener('input', () => edited(tag.id, () => { k.tag = tag.value; }));
  const body = h('textarea', { id: `tc-body-${k.id}`, maxlength: 4000, rows: 4, placeholder: t('这时候发生什么', 'What happens at this point?') });
  body.value = k.body || '';
  body.addEventListener('input', () => { edited(body.id, () => { k.body = body.value; }); grow(body); });
  queueMicrotask(() => grow(body));
  const era = h('select', { id: `tc-era-${k.id}` }, h('option', { value: '' }, t('未定', 'Unscheduled')),
    tl().eras.map((e) => h('option', { value: e.id, selected: k.era === e.id }, content(e.name))));
  era.addEventListener('change', () => placeCard({ row: r, card: k }, r, era.value, null));
  const where = h('select', { id: `tc-row-${k.id}`, 'aria-label': t('移到哪一行', 'Move to row') },
    tl().rows.map((o) => h('option', { value: o.id, selected: o === r }, content(o.name))));
  where.addEventListener('change', () => { const to = rowOf(where.value); if (to && to !== r) placeCard({ row: r, card: k }, to, k.era || '', null); });
  const tone = h('div', { class: 'seg', role: 'radiogroup', 'aria-label': t('颜色', 'Color') },
    [['', t('跟随这一行', 'Use row color')], ...Object.entries(TONES)].map(([v, label]) => h('button', { type: 'button', role: 'radio', class: v ? 'tone-' + v : '', 'aria-checked': String((k.tone || '') === v),
      onclick: () => change(() => { if (v) k.tone = v; else delete k.tone; }) }, label)));
  const close = () => { if (!k.title.trim()) { k.title = '（未命名）'; stash(); } closeDrawer(); };
  return h('div', { class: 'olForm', onkeydown: (e) => { if (e.key === 'Escape') { e.preventDefault(); close(); } } },
    h('div', { class: 'olFormGrid' }, field(title, t('标题', 'Title')), field(tag, t('标签', 'Tag'))),
    field(body, t('内容', 'Description')),
    field(era, t('时间段', 'Period')),
    h('div', { class: 'stField' }, h('span', { class: 'lbl' }, t('颜色', 'Color')), tone),
    h('div', { class: 'row olFormBar' }, h('button', { type: 'button', class: 'btn small', onclick: close, title: 'Esc' }, t('完成', 'Done')),
      h('span', { class: 'moveTo' }, t('移到', 'Move to'), where),
      h('span', { class: 'grow' }), small(t('删除这张卡片', 'Delete this card'), () => removeCard(r, k), { danger: true })));
}

// The lines between cards: each row's cards in order. Drawn from where the cards actually are, so they follow the layout.
function drawLinks(grid) {
  if (!grid.isConnected) return;
  const NS = 'http://www.w3.org/2000/svg';
  const s = (tag, attrs) => {
    const el = document.createElementNS(NS, tag);
    for (const [k, v] of Object.entries(attrs)) el.setAttribute(k, String(v));
    return el;
  };
  const g = grid.getBoundingClientRect();
  const box = (k) => {
    const el = document.getElementById(`tl-${k.id}`);
    if (!el) return null;
    const r = el.getBoundingClientRect();
    return { l: r.left - g.left, r: r.right - g.left, t: r.top - g.top, b: r.bottom - g.top };
  };
  const svg = s('svg', { class: 'tlLinks', width: grid.scrollWidth, height: grid.scrollHeight, 'aria-hidden': 'true' });
  svg.append(s('defs', {}));
  svg.firstChild.append(s('marker', { id: 'tlArrow', viewBox: '0 0 10 10', refX: 9, refY: 5, markerWidth: 6, markerHeight: 6, orient: 'auto-start-reverse' }));
  svg.querySelector('marker').append(s('path', { d: 'M0 0 L10 5 L0 10 z', class: 'tlArrowHead' }));
  const link = (a, b) => {
    if (!a || !b) return;
    let d;
    if (b.l > a.r + 4) {
      const y1 = (a.t + a.b) / 2, y2 = (b.t + b.b) / 2, mx = (a.r + b.l) / 2;
      d = `M${a.r} ${y1} C ${mx} ${y1}, ${mx} ${y2}, ${b.l - 2} ${y2}`;
    } else if (b.t >= a.b) {
      const x1 = (a.l + a.r) / 2, x2 = (b.l + b.r) / 2, my = (a.b + b.t) / 2;
      d = `M${x1} ${a.b} C ${x1} ${my}, ${x2} ${my}, ${x2} ${b.t - 2}`;
    } else return;   // backwards in time and above: no tidy way to draw it
    svg.append(s('path', { d, class: 'tlLink', 'marker-end': 'url(#tlArrow)' }));
  };
  for (const r of tl().rows) r.cards.forEach((k, i) => { if (i) link(box(r.cards[i - 1]), box(k)); });
  grid.querySelector('.tlLinks')?.remove();
  grid.prepend(svg);
}

function addEra() {
  const e = { id: uid(), name: '新时间段' };
  change(() => { tlw().eras.push(e); });
  const field = $(`era-${e.id}`);
  if (field instanceof HTMLButtonElement) field.click();
  else field?.select();
}

function removeEra(e) {
  const n = tl().rows.reduce((j, r) => j + r.cards.filter((k) => k.era === e.id).length, 0);
  change(() => {
    const w = tlw();
    w.eras = w.eras.filter((x) => x.id !== e.id);
    for (const r of w.rows) for (const k of r.cards) if (k.era === e.id) delete k.era;
  });
  toast(t(`已删除时间段「${e.name}」` + (n ? `（${n} 张卡片改为未定时间）` : ''),
    `Deleted period “${content(e.name)}”` + (n ? `. Moved ${countEn(n, 'card')} to Unscheduled.` : '')), { label: t('撤销', 'Undo'), fn: undo }, n ? 'warn' : '');
}

function flash(el) {
  el.classList.remove('flash');
  void el.offsetWidth;
  el.classList.add('flash');
}

const small = (text, fn, opts = {}) => h('button', { type: 'button', class: 'btn ghost small' + (opts.danger ? ' danger' : ''), onclick: fn,
  disabled: opts.disabled || busy, title: opts.title || null, 'aria-label': opts.label || null }, text);

function renderLane(l) {
  const ms = l.steps.flatMap((st) => missionsOf(st.id));
  const head = editing ? laneEditor(l) : [
    h('div', { class: 'row' }, h('h3', { class: 'olName' }, content(l.name)),
      h('span', { class: 'muted' }, t(`${l.steps.length} 步 · ${ms.length} 关`, `${countEn(l.steps.length, 'step')} · ${countEn(ms.length, 'mission')}`))),
    l.note ? h('p', { class: 'muted olNote' }, content(l.note)) : null,
    (l.after || []).length ? h('p', { class: 'muted small' }, t('接在 ', 'Follows '),
      l.after.map((id) => laneOf(id)?.name).filter(Boolean).map((name) => content(name)).join(t('、', ', ')), t(' 之后', '')) : null];
  const list = h('ol', { class: 'olSteps' }, l.steps.map((st, i) => renderStep(l, st, i)));
  if (editing) {
    // Dropping below the last step (or into an empty line) puts the step at the end.
    list.addEventListener('dragover', (e) => { if (drag && e.target === list) { e.preventDefault(); list.classList.add('dropInto'); } });
    list.addEventListener('dragleave', () => list.classList.remove('dropInto'));
    list.addEventListener('drop', (e) => {
      if (!drag || e.target !== list) return;
      e.preventDefault();
      const d = drag;
      endDrag();
      moveStep(d.lane, d.step, l, l.steps.length - (d.lane === l ? 1 : 0));
    });
  }
  return h('section', { class: 'olLane', id: `lane-${l.id}`, 'data-tone': l.tone || 'edf', 'aria-label': content(l.name) },
    h('div', { class: 'olLaneTop' }, h('span', { class: 'olMark', 'aria-hidden': 'true' }, flow().indexOf(l) + 1), h('div', { class: 'olLaneText' }, head)), list,
    editing ? small(t('＋ 在最后加一步', '+ Add a step at the end'), () => addStep(l, l.steps.length)) : null);
}

// Move a world line up or down the reading order. Only lines at the same depth (following the same number of lines)
// can trade places: a line never goes above one it follows.
function laneNeighbour(l, d) {
  const col = columns().find((c) => c.includes(l));
  return col?.[col.indexOf(l) + d] || null;
}

function moveLaneFlow(l, d) {
  const o = laneNeighbour(l, d);
  if (!o) return;
  change(() => { const a = data.lanes.indexOf(l), b = data.lanes.indexOf(o); [data.lanes[a], data.lanes[b]] = [data.lanes[b], data.lanes[a]]; });
  $(`lane-${l.id}`)?.scrollIntoView({ block: 'nearest', behavior: 'smooth' });
}

function laneEditor(l) {
  const name = h('input', { type: 'text', id: `ln-${l.id}`, class: 'olNameInput', maxlength: 40, value: l.name, 'aria-label': t('世界线名称', 'World line name'), placeholder: t('世界线名称', 'World line name') });
  name.addEventListener('input', () => edited(name.id, () => { l.name = name.value; }));
  name.addEventListener('change', () => { if (!l.name.trim()) { l.name = '（未命名）'; name.value = l.name; stash(); } });
  const note = h('textarea', { id: `lnote-${l.id}`, maxlength: 1000, rows: 2, placeholder: t('这条线讲什么（可空）', 'What happens in this world line? (optional)'), 'aria-label': t('说明', 'Description') });
  note.value = l.note || '';
  note.addEventListener('input', () => { edited(note.id, () => { l.note = note.value; }); grow(note); });
  const tone = h('div', { class: 'seg', role: 'radiogroup', 'aria-label': t('颜色', 'Color') }, Object.entries(TONES).map(([v, label]) =>
    h('button', { type: 'button', role: 'radio', class: 'tone-' + v, 'aria-checked': String((l.tone || 'edf') === v), onclick: () => change(() => { l.tone = v; }) }, label)));
  const others = data.lanes.filter((o) => o !== l);
  const after = h('div', { class: 'choices' }, others.length ? others.map((o) => {
    const box = h('input', { type: 'checkbox', checked: (l.after || []).includes(o.id) });
    box.addEventListener('change', () => change(() => { l.after = box.checked ? [...new Set([...(l.after || []), o.id])] : (l.after || []).filter((x) => x !== o.id); }));
    return h('label', {}, box, content(o.name));
  }) : h('span', { class: 'muted' }, t('（还没有别的世界线）', 'No other world lines yet.')));
  const more = h('details', { class: 'olMore', id: `lmore-${l.id}` }, h('summary', {}, t('说明、颜色、接在哪些线后面', 'Description, color and preceding world lines')),
    h('div', { class: 'stField' }, note), h('div', { class: 'stField' }, h('span', { class: 'lbl' }, t('颜色', 'Color')), tone),
    h('div', { class: 'stField' }, h('span', { class: 'lbl' }, t('接在哪些线后面（几条线汇合就都勾上）', 'Which world lines lead here? Select all that converge here.')), after));
  if (!l.name || l.name === '新世界线') more.open = true;
  queueMicrotask(() => grow(note));
  return [h('div', { class: 'row olLaneHead' }, name,
    small('↑', () => moveLaneFlow(l, -1), { disabled: !laneNeighbour(l, -1), label: t('把这条线往上移', 'Move this world line up'), title: t('往上移（只和同一层的线换位）', 'Move up (only past lines at the same level)') }),
    small('↓', () => moveLaneFlow(l, 1), { disabled: !laneNeighbour(l, 1), label: t('把这条线往下移', 'Move this world line down'), title: t('往下移（只和同一层的线换位）', 'Move down (only past lines at the same level)') }),
    small(t('删除', 'Delete'), () => removeLane(l), { danger: true, label: t(`删除世界线「${l.name}」`, `Delete world line “${content(l.name)}”`) })), more];
}

function swap(arr, i, d) {
  const j = i + d;
  if (j >= 0 && j < arr.length) [arr[i], arr[j]] = [arr[j], arr[i]];
}

function renderStep(l, st, i) {
  const ms = missionsOf(st.id);
  const linkable = book && savedSteps().has(st.id);
  const open = editing && openStep === st.id;
  const item = h('li', { class: 'olStep' + (open ? ' open' : ''), id: `step-${st.id}`, 'data-tone': st.tone || null }, h('span', { class: 'olDot' }, i + 1));
  if (open) item.append(stepEditor(l, st, i));
  else {
    const cardAttrs = editing ? { class: 'olCard', tabindex: 0, role: 'button', 'aria-label': t(`编辑第 ${i + 1} 步「${st.title}」`, `Edit step ${i + 1}: ${content(st.title)}`),
      onclick: (e) => { if (!e.target.closest('a')) openForm(st.id); },
      onkeydown: (e) => stepKeys(e, l, st, i) } : { class: 'olCard' };
    item.append(h('div', cardAttrs,
      h('h3', {}, editing ? h('span', { class: 'olGrip', draggable: 'true', title: t('拖动到别的位置或别的线（或选中后按 Alt+方向键）', 'Drag to another position or world line, or focus the card and press Alt + an arrow key.'), 'aria-hidden': 'true' }, '⠿') : null,
        content(st.title), st.tag ? h('span', { class: 'olTag' }, content(st.tag)) : null),
      st.body ? h('p', {}, content(st.body)) : null));
  }
  // The missions written for this step, and (for its group) a way to write one more.
  if (ms.length || (state.editable && linkable)) {
    item.append(h('ul', { class: 'olMissions', 'aria-label': t(`第 ${i + 1} 步的关卡`, `Missions for step ${i + 1}`) },
      ms.map((m) => h('li', {}, h('a', { href: `/story.html?group=${encodeURIComponent(group ?? '')}&id=${m.id}` },
        h('span', { class: 'olMNo' }, t(`第 ${m.n} 关`, `Mission ${m.n}`)), content(m.title)), h('span', { class: 'badge st-' + m.status }, STATUS[m.status] || m.status))),
      state.editable && linkable ? h('li', {}, h('a', { class: 'olWrite', href: `/story.html?group=${encodeURIComponent(group ?? '')}&new=1&book=${book}&step=${encodeURIComponent(st.id)}` }, t('＋ 写关卡', '+ Write a mission'))) : null));
  } else if (editing && !linkable) {
    item.append(h('p', { class: 'muted small olMissions' }, t('保存大纲后就能给这一步写关卡', 'Save the outline to write missions for this step.')));
  }
  // The 设定集 entries that appear in this step.
  const ds = book ? designs.filter((d) => d.book === book && d.steps.includes(st.id)) : [];
  if (ds.length || (state.editable && linkable)) {
    const g = encodeURIComponent(group ?? '');
    item.append(h('p', { class: 'olDesigns small', 'aria-label': t(`第 ${i + 1} 步的设定`, `Design entries for step ${i + 1}`) }, ds.length ? h('span', { class: 'muted' }, t('设定：', 'Design entries: ')) : null,
      ds.map((d) => h('a', { class: 'tag', href: `/design.html?group=${g}&id=${d.id}` }, content(d.name))),
      state.editable && linkable ? h('a', { class: 'olWrite', href: `/design.html?group=${g}&new=1&book=${book}&step=${encodeURIComponent(st.id)}` }, t('＋ 设定', '+ Add a design entry')) : null));
  }
  if (editing && !open) {
    const grip = item.querySelector('.olGrip');
    grip.addEventListener('dragstart', (e) => {
      drag = { lane: l, step: st };
      e.dataTransfer.effectAllowed = 'move';
      e.dataTransfer.setData('text/plain', st.id);
      e.dataTransfer.setDragImage(item, 16, 16);
      item.classList.add('dragging');
      document.body.classList.add('dragActive');
    });
    grip.addEventListener('dragend', endDrag);
    item.addEventListener('dragover', (e) => {
      if (!drag || drag.step === st) return;
      e.preventDefault();
      const above = e.clientY < item.getBoundingClientRect().top + item.offsetHeight / 2;
      item.classList.toggle('dropBefore', above);
      item.classList.toggle('dropAfter', !above);
    });
    item.addEventListener('dragleave', () => item.classList.remove('dropBefore', 'dropAfter'));
    item.addEventListener('drop', (e) => {
      if (!drag || drag.step === st) return;
      e.preventDefault();
      const above = item.classList.contains('dropBefore');
      const d = drag;
      endDrag();
      let to = i + (above ? 0 : 1);
      if (d.lane === l && d.lane.steps.indexOf(d.step) < to) to -= 1;
      moveStep(d.lane, d.step, l, to);
    });
  }
  return item;
}

function endDrag() {
  drag = null;
  document.body.classList.remove('dragActive');
  for (const el of document.querySelectorAll('.dragging, .dropBefore, .dropAfter, .dropInto')) el.classList.remove('dragging', 'dropBefore', 'dropAfter', 'dropInto');
}

// Keys on a step (editing): Enter opens it, Alt+↑/↓ moves it in its line, Alt+←/→ to the same place in the line above /
// below it on the page,
// Delete removes it (undoable).
function stepKeys(e, l, st, i) {
  if (e.key === 'Enter' || e.key === ' ') { e.preventDefault(); openForm(st.id); return; }
  if (e.key === 'Delete') { e.preventDefault(); removeStep(l, st); return; }
  if (!e.altKey) return;
  const order = flow();
  const li = order.indexOf(l);
  const move = { ArrowUp: [l, i - 1], ArrowDown: [l, i + 1], ArrowLeft: [order[li - 1], i], ArrowRight: [order[li + 1], i] }[e.key];
  if (!move) return;
  e.preventDefault();
  const [to, at] = move;
  if (!to || at < 0 || (to === l && at >= l.steps.length)) return;
  moveStep(l, st, to, Math.min(at, to.steps.length - (to === l ? 1 : 0)));
  $(`step-${st.id}`)?.querySelector('.olCard')?.focus();
}

function moveStep(from, st, to, index) {
  const at = from.steps.indexOf(st);
  if (at < 0 || (from === to && at === index)) return;
  change(() => {
    from.steps.splice(at, 1);
    to.steps.splice(Math.max(0, Math.min(index, to.steps.length)), 0, st);
  });
  flash($(`step-${st.id}`));
  if (from !== to) {
    const position = to.steps.indexOf(st) + 1;
    toast(t(`「${st.title}」移到了「${to.name}」第 ${position} 步`, `Moved “${content(st.title)}” to step ${position} of “${content(to.name)}”.`), { label: t('撤销', 'Undo'), fn: undo });
  }
}

function stepEditor(l, st, i) {
  const field = (key, input, label) => h('div', { class: 'stField' }, h('label', { for: input.id }, label), input);
  const title = h('input', { type: 'text', id: `st-title-${st.id}`, maxlength: 80, value: st.title, autocomplete: 'off' });
  title.addEventListener('input', () => edited(title.id, () => { st.title = title.value; }));
  const tag = h('input', { type: 'text', id: `st-tag-${st.id}`, maxlength: 20, value: st.tag || '', placeholder: t('比如「关卡」「剧情」「DLC」', 'For example: Mission, Story, DLC'), autocomplete: 'off' });
  tag.addEventListener('input', () => edited(tag.id, () => { st.tag = tag.value; }));
  const body = h('textarea', { id: `st-body-${st.id}`, maxlength: 4000, rows: 4, placeholder: t('这一步发生什么', 'What happens in this step?') });
  body.value = st.body || '';
  body.addEventListener('input', () => { edited(body.id, () => { st.body = body.value; }); grow(body); });
  queueMicrotask(() => grow(body));
  const tone = h('div', { class: 'seg', role: 'radiogroup', 'aria-label': t('颜色', 'Color') },
    [['', t('跟随线', 'Use world line color')], ...Object.entries(TONES)].map(([v, label]) => h('button', { type: 'button', role: 'radio', class: v ? 'tone-' + v : '', 'aria-checked': String((st.tone || '') === v),
      onclick: () => change(() => { if (v) st.tone = v; else delete st.tone; }) }, label)));
  const li = data.lanes.indexOf(l);
  const where = h('select', { id: `st-lane-${st.id}`, 'aria-label': t('移到哪条线', 'Move to world line') },
    data.lanes.map((o) => h('option', { value: o.id, selected: o === l }, content(o.name))));
  where.addEventListener('change', () => { const to = laneOf(where.value); if (to && to !== l) moveStep(l, st, to, to.steps.length); });
  const close = () => {
    if (!st.title.trim()) { st.title = '（未命名）'; stash(); }
    openStep = null;
    typed = null;
    render();
    $(`step-${st.id}`)?.querySelector('.olCard')?.focus();
  };
  return h('div', { class: 'olForm', onkeydown: (e) => { if (e.key === 'Escape') { e.preventDefault(); close(); } } },
    h('div', { class: 'olFormGrid' }, field('title', title, t('标题', 'Title')), field('tag', tag, t('标签', 'Tag'))),
    field('body', body, t('内容', 'Description')),
    h('div', { class: 'stField' }, h('span', { class: 'lbl' }, t('颜色（区分同一条线里不同来源的步骤）', 'Color (to distinguish steps from different sources)')), tone),
    h('div', { class: 'row olFormBar' }, h('button', { type: 'button', class: 'btn small', onclick: close, title: 'Esc' }, t('完成', 'Done')),
      small('↑', () => moveStep(l, st, l, i - 1), { disabled: i === 0, label: t('上移', 'Move up'), title: t('上移（Alt+↑）', 'Move up (Alt+↑)') }),
      small('↓', () => moveStep(l, st, l, i + 1), { disabled: i === l.steps.length - 1, label: t('下移', 'Move down'), title: t('下移（Alt+↓）', 'Move down (Alt+↓)') }),
      h('span', { class: 'moveTo' }, t('移到', 'Move to'), where), li >= 0 ? small(t('＋ 在下面插一步', '+ Insert a step below'), () => addStep(l, i + 1)) : null,
      h('span', { class: 'grow' }), small(t('删除这一步', 'Delete this step'), () => removeStep(l, st), { danger: true })));
}

function openForm(id) {
  openStep = id;
  tlOpen = null;
  typed = null;
  render();
  $(`st-title-${id}`)?.focus();
}

function addStep(l, at) {
  const st = { id: uid(), tag: '', title: '新的一步', body: '' };
  change(() => l.steps.splice(at, 0, st));
  openForm(st.id);
  $(`st-title-${st.id}`)?.select();
}

function addLane() {
  const l = { id: uid(), name: '新世界线', note: '', tone: 'edf', after: [], steps: [] };
  change(() => data.lanes.push(l));
  const input = $(`ln-${l.id}`);
  input?.scrollIntoView({ block: 'center', behavior: 'smooth' });
  input?.focus();
  input?.select();
}

function removeStep(l, st) {
  const n = missionsOf(st.id).length;
  change(() => { l.steps.splice(l.steps.indexOf(st), 1); if (openStep === st.id) openStep = null; });
  const notice = t(`已删除「${st.title}」`, `Deleted “${content(st.title)}”.`);
  const linked = n ? t(`；有 ${n} 个关卡关联着这一步，保存后它们会显示「大纲里已没有这一步」`, ` After saving, ${countEn(n, 'linked mission')} will show that this step was removed.`) : '';
  toast(notice + linked, { label: t('撤销', 'Undo'), fn: undo }, n ? 'warn' : '');
}

function removeLane(l) {
  const n = l.steps.reduce((k, st) => k + missionsOf(st.id).length, 0);
  change(() => {
    data.lanes.splice(data.lanes.indexOf(l), 1);
    for (const o of data.lanes) o.after = (o.after || []).filter((id) => id !== l.id);
  });
  const notice = t(`已删除世界线「${l.name}」和它的 ${l.steps.length} 步`, `Deleted world line “${content(l.name)}” and its ${countEn(l.steps.length, 'step')}.`);
  const linked = n ? t(`（${n} 个关卡关联着它们）`, ` ${countEn(n, 'mission')} linked to these steps.`) : '';
  toast(notice + linked, { label: t('撤销', 'Undo'), fn: undo }, n ? 'warn' : '');
}

function asText() {
  const sections = [];
  if (data.title) sections.push('# ' + content(data.title));
  for (const l of flow()) {
    const name = content(l.name);
    const parents = (l.after || []).map(laneOf).filter(Boolean).map((lane) => content(lane.name)).join(t('、', ', '));
    const heading = t(`【${name}】`, `## ${name}`) + (parents ? t(`（接在 ${parents} 之后）`, ` (follows ${parents})`) : '');
    const lines = [heading];
    if (l.note) lines.push(content(l.note));
    l.steps.forEach((st, i) => {
      const tag = st.tag ? t(`［${st.tag}］`, ` [${content(st.tag)}]`) : '';
      lines.push(`${i + 1}. ${content(st.title)}${tag}`);
      if (st.body) lines.push('   ' + content(st.body).replace(/\n/g, '\n   '));
    });
    sections.push(lines.join('\n'));
  }
  return sections.join('\n\n');
}

async function copyOutline() {
  toast((await copyText(asText())) ? t('已复制为文字', 'Outline copied') : t('复制失败：浏览器不让访问剪贴板', 'Copy failed. Your browser blocked clipboard access.'));
}

// ---- saving ----

async function save() {
  if (busy || !dirty() || !state?.editable) return;
  busy = true;
  problem = null;
  error('');
  status();
  const key = draftKey();
  try {
    const out = await api('/api/outline/save', { group, book: book || 0, outline: data, version: book ? version : 0, note: $('saveNote').value });
    drafts.drop(key);
    book = out.book;
    busy = false;
    $('saveNote').value = '';
    historyRows = null;
    await load();
    toast(t(`大纲已保存（第 ${out.version} 版）`, `Outline saved (version ${out.version})`));
  } catch (e) {
    busy = false;
    if (e.status === 409 && book) { await mergeLatest(); return; }
    problem = { kind: 'error', text: t('保存失败：', 'Save failed: ') + e.message };
    render();
  }
}

// Someone saved since my edits began: merge their version into mine. Nothing both of us changed: save the merge
// straight away. Otherwise show it (mine kept where we both changed), list those items and let the user choose.
let merging = null;      // {mine, theirs, origin, fresh}: what the merge shown was made from
async function mergeLatest() {
  let fresh;
  try { fresh = await api(`/api/outline?group=${encodeURIComponent(group ?? '')}&book=${book}`); } catch (e) {
    problem = { kind: 'error', text: t('保存失败：', 'Save failed: ') + e.message };
    render();
    return;
  }
  if (fresh.book !== book || !fresh.outline) {
    problem = { kind: 'gone', text: t('这份大纲已经被删掉了；可以「复制我的为文字」后新建一份。', 'This outline was deleted. Copy your draft as text and start a new outline.') };
    render();
    return;
  }
  merging = { mine: data, origin: JSON.parse(origin), fresh };
  applyMerge('mine');
  historyRows = null;
  if (!problem) { toast(t(`${People.name(fresh.updated_by)} 刚保存过；已合并他们的改动，没有冲突，正在保存`, `${People.name(fresh.updated_by)} saved meanwhile. Their changes were merged without conflicts; saving.`)); await save(); }
}

function applyMerge(prefer) {
  const { mine, origin: from, fresh } = merging;
  const r = OutlineVersions.merge(from, mine, fresh.outline, prefer);
  snapshot();
  data = r.merged;
  state = { ...state, version: fresh.version, updated_by: fresh.updated_by, updated_at: fresh.updated_at };
  base = JSON.stringify(fresh.outline);
  origin = base;
  version = fresh.version;
  stash();
  problem = r.conflicts.length ? { kind: 'conflict', prefer, list: r.conflicts,
    text: t(`${People.name(fresh.updated_by)} 在你编辑时保存了第 ${fresh.version} 版。他们的改动已经合并进来；下面 ${r.conflicts.length} 处你们都改了，现在用的是${prefer === 'mine' ? '你的' : '对方的'}。检查后再保存：`,
      `${People.name(fresh.updated_by)} saved version ${fresh.version} while you were editing. Their changes are merged in; you both changed the ${countEn(r.conflicts.length, 'item')} below, now showing ${prefer === 'mine' ? 'yours' : 'theirs'}. Check, then save:`) } : null;
  render();
}

function remerge(prefer) { if (merging) applyMerge(prefer); }

function conflictText(c) {
  const what = { L: t('世界线', 'World line'), S: t('步骤', 'Step'), E: t('时间段', 'Period'), R: t('时间线行', 'Timeline row'), C: t('时间线卡片', 'Timeline card') }[c.kind] || t('大纲名称', 'Outline title');
  const side = (v) => (v === 'gone' ? t('删了', 'deleted it') : t('改了', 'changed it'));
  return `${what}「${content(c.name)}」：${t('你', 'you')}${side(c.mine)}，${t('对方', 'they')}${side(c.theirs)}`;
}

// ---- version history ----
// Every save of this outline, newest first: who, when, its note and size. 看改动 shows what that save changed (against the
// version before it); 恢复 puts that version into the editor as a change (undoable), to be saved as the newest version.

async function loadHistory() {
  const q = new URLSearchParams({ group: group ?? '', book: String(book) });
  historyRows = 'loading';
  renderHistory();
  try { historyRows = (await api('/api/outline/history?' + q)).rows; } catch (e) { historyRows = null; error(t('读取历史失败：', 'Could not load the history: ') + e.message); }
  renderHistory();
}

const revisions = new Map();   // `${group}/${book}/${version}` -> outline
async function revision(v) {
  const key = `${group}/${book}/${v}`;
  if (!revisions.has(key)) revisions.set(key, (await api('/api/outline/history?' + new URLSearchParams({ group: group ?? '', book: String(book), version: String(v) }))).outline);
  return revisions.get(key);
}

function renderHistory() {
  const box = $('historyBox');
  const show = historyOpen && !!state?.me && !!book;
  box.classList.toggle('hide', !show);
  $('historyBtn').setAttribute('aria-expanded', String(show));
  $('historyBtn').classList.toggle('on', show);
  if (!show) return;
  if (historyRows == null) { loadHistory(); return; }
  if (historyRows === 'loading') { $('history').replaceChildren(h('p', { class: 'muted small' }, t('读取中…', 'Loading…'))); return; }
  $('historyInfo').textContent = t(`${historyRows.length} 个版本 · 保留最近 200 个`, `${countEn(historyRows.length, 'version')} · The latest 200 are kept`);
  $('history').replaceChildren(h('ol', { class: 'olHistory' }, historyRows.map((r, i) => {
    const prev = historyRows[i + 1];
    const detail = h('div', { class: 'olDiff hide' });
    const look = small(t('看改动', 'Show changes'), async () => {
      if (!detail.classList.contains('hide')) { detail.classList.add('hide'); return; }
      detail.replaceChildren(h('p', { class: 'muted small' }, t('读取中…', 'Loading…')));
      detail.classList.remove('hide');
      try {
        const [before, after] = await Promise.all([prev ? revision(prev.version) : null, revision(r.version)]);
        detail.replaceChildren(diffView(OutlineVersions.diff(before, after), prev ? null : t('第一次保存', 'First save')));
      } catch (e) { detail.replaceChildren(h('p', { class: 'bad small' }, e.message)); }
    });
    const now = r.version === state.version;
    const restore = state.editable && !now ? small(t('恢复这个版本', 'Restore this version'), async () => {
      try {
        const o = await revision(r.version);
        change(() => { data = structuredClone(o); });
        editing = true;
        if (!$('saveNote').value) $('saveNote').value = t(`恢复到第 ${r.version} 版`, `Restore version ${r.version}`);
        render();
        toast(t(`已把第 ${r.version} 版放进编辑区：保存后它成为最新版，现在的版本仍留在历史里`, `Version ${r.version} is in the editor. Save to make it the newest version; the current one stays in the history.`), { label: t('撤销', 'Undo'), fn: undo });
      } catch (e) { error(e.message); }
    }) : null;
    const compare = !now ? small(t('和当前比', 'Compare with current'), async () => {
      detail.replaceChildren(h('p', { class: 'muted small' }, t('读取中…', 'Loading…')));
      detail.classList.remove('hide');
      try { detail.replaceChildren(diffView(OutlineVersions.diff(await revision(r.version), data), t('从这个版本到现在（含没保存的改动）', 'From this version to now, unsaved changes included'))); } catch (e) { detail.replaceChildren(h('p', { class: 'bad small' }, e.message)); }
    }) : null;
    return h('li', { class: 'olRev' + (now ? ' now' : '') },
      h('div', { class: 'row' }, h('b', {}, t(`第 ${r.version} 版`, `Version ${r.version}`)), now ? h('span', { class: 'badge' }, t('当前', 'Current')) : null,
        h('span', { class: 'muted small' }, r.saved_by ? People.chip(r.saved_by) : '?', ` · ${r.saved_at ? when(r.saved_at) : t('时间不详', 'unknown time')} · ` + t(`${r.lanes} 条线 ${r.steps} 步`, `${countEn(r.lanes, 'line')}, ${countEn(r.steps, 'step')}`)),
        h('span', { class: 'grow' }), look, compare, restore),
      r.note ? h('p', { class: 'olRevNote' }, r.note) : null, detail);
  })));
}

function diffView(list, heading) {
  const mark = { add: '＋', remove: '－', change: '～', move: '↕' };
  const verb = { add: t('新增', 'Added'), remove: t('删除', 'Removed'), change: t('修改', 'Changed'), move: t('移动', 'Moved') };
  return h('div', {}, heading ? h('p', { class: 'muted small' }, heading) : null,
    list.length ? h('ul', { class: 'olDiffList' }, list.map((d) => h('li', { class: 'd-' + d.kind },
      h('span', { class: 'olDiffMark', 'aria-hidden': 'true' }, mark[d.kind]),
      `${verb[d.kind]}${d.what}${d.name ? `「${content(d.name)}」` : ''}`,
      d.fields.length ? h('ul', {}, d.fields.map((f) => f.from.length + f.to.length > 60
        ? h('li', {}, h('details', {}, h('summary', {}, f.field), h('div', { class: 'olDiffText' }, h('div', { class: 'old' }, f.from || t('（空）', '(empty)')), h('div', { class: 'new' }, f.to || t('（空）', '(empty)')))))
        : h('li', {}, `${f.field}：`, h('span', { class: 'old' }, f.from || t('（空）', '(empty)')), ' → ', h('span', { class: 'new' }, f.to || t('（空）', '(empty)'))))) : null)))
      : h('p', { class: 'muted small' }, t('没有改动。', 'No changes.')));
}

async function discardMine() {
  drafts.drop(draftKey());
  problem = null;
  past.length = future.length = 0;
  await load();
}

// ---- loading, switching ----

async function load() {
  const q = new URLSearchParams();
  if (group != null) q.set('group', group);
  if (book) q.set('book', book);
  const [answer, story, design] = await Promise.all([api('/api/outline' + (q.size ? '?' + q : '')),
    api('/api/story' + (group == null ? '' : '?group=' + encodeURIComponent(group))).catch(() => null),
    api('/api/design' + (group == null ? '' : '?group=' + encodeURIComponent(group))).catch(() => null)]);
  state = answer;
  designs = design && design.group === state.group ? design.rows : [];
  group = state.group;
  if (book !== 0 || !state.member) book = state.book || null;
  if (book === null && state.member && !state.books.length) book = 0;   // nothing yet: the first save makes outline 1
  data = book && state.outline ? structuredClone(state.outline) : structuredClone(EMPTY);
  base = JSON.stringify(data);
  origin = base;
  version = book ? state.version : 0;
  merging = null;
  missions = story && story.group === group ? story.rows.map((r, i) => ({ ...r, n: i + 1 })) : [];
  past.length = future.length = 0;
  typed = null;
  const d = state.editable ? drafts.get(draftKey()) : null;
  offer = d?.data && JSON.stringify(d.data) !== base ? d : null;
  if (d && !offer) drafts.drop(draftKey());
  People.showMe($('me'), state.me);
  $('auth').textContent = state.me ? t('退出', 'Sign out') : t('登录', 'Sign in');
  $('auth').href = state.me ? '/logout' : '/login.html';
  $('groupBar').classList.toggle('hide', groupButtons($('group'), state.groups, group, switchGroup) < 2);
  renderBooks();
  render();
  if (firstLoad) {
    firstLoad = false;
    const target = location.hash.startsWith('#step-') || location.hash.startsWith('#lane-') ? document.getElementById(decodeURIComponent(location.hash.slice(1))) : null;
    if (target) { target.scrollIntoView({ block: 'center' }); flash(target); }
  }
}

// The group's outlines as buttons, the shown one pressed; the address keeps ?book= so a link opens the same one.
function renderBooks() {
  const list = state.books.map((b) => ({ book: b.book, label: (b.main ? '★ ' : '') + outlineName(b.title, b.book) + (b.lanes ? '' : t('（空）', ' (empty)')) }));
  if (book === 0 && state.member) list.push({ book: 0, label: t('新大纲（还没保存）', 'New outline (unsaved)') });
  $('books').replaceChildren(...list.map((b) => h('button', { type: 'button', class: 'chip', 'aria-pressed': String(b.book === book),
    onclick: () => { if (b.book !== book) leave(() => { book = b.book; return b.book ? load() : null; }); } }, b.label)));
  $('newBook').classList.toggle('hide', !state.member || book === 0);
  $('bookBar').classList.toggle('hide', list.length < 2 && !state.member);
  const url = new URL(location.href);
  if (book) url.searchParams.set('book', book); else url.searchParams.delete('book');
  if (url.href !== location.href) history.replaceState(null, '', url);
}

// Switching away keeps unsaved edits as a draft (offered again on coming back). Only where this browser cannot keep
// drafts does a switch with unsaved edits need a second click.
let leaveArmed = false;
function leave(go) {
  if (dirty() && !drafts.ok && !leaveArmed) {
    leaveArmed = true;
    error(t('当前大纲有改动还没保存（这个浏览器存不了草稿）：先保存，或再点一次放弃改动', 'Your changes are unsaved and this browser cannot store a draft. Save first or select again to discard them.'));
    return;
  }
  if (dirty()) toast(t('没保存的改动已留作本机草稿，回到这份大纲时可以恢复', 'A local draft was kept. Return to this outline to restore it.'));
  leaveArmed = false;
  error('');
  problem = null;
  openStep = null;
  historyRows = null;
  const next = go();
  if (next) next.catch((e) => error(e.message));
}
function switchGroup(g) { leave(() => { group = g; book = null; return load(); }); }

$('newBook').addEventListener('click', () => leave(() => {
  book = 0;
  data = structuredClone(EMPTY);
  base = JSON.stringify(EMPTY);
  origin = base;
  version = 0;
  historyOpen = false;
  state.updated_at = null;
  state.author = null;
  past.length = future.length = 0;
  const d = drafts.get(draftKey());
  offer = d?.data && JSON.stringify(d.data) !== base ? d : null;
  editing = true;
  renderBooks();
  render();
  $('titleInput').focus();
}));
$('titleInput').addEventListener('input', () => edited('titleInput', () => { data.title = $('titleInput').value; }));
$('edit').addEventListener('click', () => { editing = !editing; openStep = null; render(); });
$('addLane').addEventListener('click', addLane);
$('undo').addEventListener('click', undo);
$('redo').addEventListener('click', redo);
$('save').addEventListener('click', save);
$('copy').addEventListener('click', copyOutline);
$('historyBtn').addEventListener('click', () => { historyOpen = !historyOpen; if (historyOpen) historyRows = null; renderHistory(); });
$('saveNote').addEventListener('keydown', (e) => { if (e.key === 'Enter') { e.preventDefault(); save(); } });
$('removeBook').addEventListener('click', async () => {
  const btn = $('removeBook');
  if (btn.dataset.armed !== '1') { btn.dataset.armed = '1'; const name = outlineName(data.title, book); btn.textContent = t(`再点一次删除「${name}」`, `Click again to delete “${name}”`); return; }
  busy = true;
  error('');
  render();
  try {
    await api('/api/outline/remove', { group, book, version });
    drafts.drop(draftKey());
    book = null;
    editing = false;
    await load();
    toast(t('已删除这份大纲', 'Outline deleted'));
  } catch (e) { error(t('删除失败：', 'Delete failed: ') + e.message); } finally { busy = false; btn.dataset.armed = ''; btn.textContent = t('删除这份大纲', 'Delete outline'); render(); }
});
document.addEventListener('keydown', (e) => {
  const mod = e.ctrlKey || e.metaKey;
  if (mod && e.key.toLowerCase() === 's') { e.preventDefault(); save(); return; }
  if (!state?.editable) return;
  const t = e.target;
  if (t instanceof HTMLElement && (t.isContentEditable || /^(INPUT|TEXTAREA|SELECT)$/.test(t.tagName))) return;
  if (mod && !e.shiftKey && e.key.toLowerCase() === 'z') { e.preventDefault(); undo(); }
  else if (mod && (e.key.toLowerCase() === 'y' || (e.shiftKey && e.key.toLowerCase() === 'z'))) { e.preventDefault(); redo(); }
});
window.addEventListener('beforeunload', (e) => { if (dirty() && !drafts.ok) e.preventDefault(); });
load().catch((e) => { error(t('加载失败：', 'Load failed: ') + e.message); $('board').textContent = t('暂时无法加载大纲，请刷新重试。', 'Unable to load this outline. Refresh to try again.'); });
