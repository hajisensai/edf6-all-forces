// The installer window's page (tools/installer_ui.py). Every call goes through pywebview's js_api bridge
// (window.pywebview.api.*, each returning a Promise of plain JSON; a failure is {error}). Text from the installer's
// output, the test site's case titles and file names is shown as text only (textContent), never as HTML.
'use strict';

// The page's texts come from the installer (installer_page_text.py through tr: info.texts, in the language in use,
// info.languages the ones to pick from), so a language added to i18n/ needs nothing here.
let info = { lang: 'zh-CN', build: '', game: '', modes: [], texts: {}, languages: [] };
let L = info.texts;
const $ = (id) => document.getElementById(id);
const fmt = (s, ...a) => s.replace(/\{(\d)\}/g, (_, i) => String(a[Number(i)]));
const kb = (n) => (n >= 1 << 20 ? (n / (1 << 20)).toFixed(1) + ' MB' : Math.max(1, Math.round(n / 1024)) + ' KB');
const api = () => window.pywebview.api;

function el(tag, text, cls) {
  const e = document.createElement(tag);
  if (text !== undefined) e.textContent = text;
  if (cls) e.className = cls;
  return e;
}

function show(id, on) { $(id).hidden = !on; }

function syncGameBar() {
  const hasGame = Boolean(info.game);
  // Show the drive letter capitalized (D:\Steam\...): the path itself is kept as the backend reported it.
  $('game').textContent = info.game ? info.game.replace(/^([a-z]):/, (m, d) => d.toUpperCase() + ':') : L.noGame;
  $('game-dot').classList.toggle('missing', !hasGame);
  $('game-state').textContent = hasGame ? L.gameFound : L.gameMissing;
  $('game-state').classList.toggle('missing', !hasGame);
}

function syncWindowButtons() {
  const isMax = document.body.classList.contains('maximized');
  $('win-min').title = $('win-min').ariaLabel = L.winMin;
  $('win-max').title = $('win-max').ariaLabel = isMax ? L.winRestore : L.winMax;
  $('win-close').title = $('win-close').ariaLabel = L.winClose;
}

function renderTaskProgress() {
  const fill = $('task-progress-fill');
  const label = $('task-progress-label');
  const pct = $('task-progress-pct');
  if (!running && lastTaskCode !== null) {
    fill.className = lastTaskCode === 0 ? 'task-progress-fill done' : 'task-progress-fill err';
    const ratio = lastTaskCode === 0 ? 100 : (taskStageTotal > 0 ? Math.min(99, Math.round((taskStageDone / taskStageTotal) * 100)) : 0);
    fill.style.width = ratio + '%';
    label.textContent = lastTaskCode === 0 ? L.progressDone : L.progressFailed;
    pct.textContent = ratio + '%';
    return;
  }
  if (taskStageTotal > 0 && taskStageDone > 0) {
    const ratio = Math.min(99, Math.round((taskStageDone / taskStageTotal) * 100));
    fill.className = 'task-progress-fill';
    fill.style.width = ratio + '%';
    label.textContent = fmt(L.progressStage, taskStageDone, taskStageTotal, taskStageName);
    pct.textContent = ratio + '%';
  } else {
    fill.className = 'task-progress-fill indeterminate';
    fill.style.width = '';
    label.textContent = L.progressRunning;
    pct.textContent = running ? '…' : '0%';
  }
}

function renderTaskHeader() {
  if (!currentTaskMode) return;
  $('task-title').textContent = (L.modes && L.modes[currentTaskMode]) || currentTaskMode;
  if (running) $('task-state').textContent = L.running;
  else if (lastTaskCode !== null) $('task-state').textContent = lastTaskCode === 0 ? L.done : fmt(L.failed, lastTaskCode);
  else $('task-state').textContent = '';
  $('task-cancel').textContent = abortArmed ? L.abortConfirm : L.abortTask;
  renderTaskProgress();
}

let launchState = 'idle';
let launchPollTimer = null;
let archiveProgress = '';

function syncArchives(busy) {
  const a = info.archives || {};
  const box = $('archive-toggle');
  const working = ['packing', 'unpacking'].includes(launchState);
  show('archive-option', Boolean(info.game && (info.af_installed || a.count || a.error)));
  box.disabled = busy || Boolean(a.error) || !a.total;
  box.checked = working ? launchState === 'packing' : !!a.total && a.count === a.total;
  box.indeterminate = !working && !!a.count && a.count < a.total;
  show('archive-upgrade', !working && box.checked && !!a.pending && !!info.af_installed);
  $('archive-upgrade').disabled = busy;
  show('archive-restore', box.indeterminate);
  $('archive-restore').disabled = busy;
  $('archive-note').textContent = working ? [archiveProgress, L.archiveWait].filter(Boolean).join(' · ')
    : a.error || (box.indeterminate ? fmt(L.archivePartial, a.count, a.total)
      : box.checked ? fmt(L.archiveDone, (a.saved / 1073741824).toFixed(2)) : L.archiveStart);
}

$('archive-toggle').addEventListener('change', () => changeArchives($('archive-toggle').checked));
$('archive-upgrade').addEventListener('click', () => changeArchives(true));
$('archive-restore').addEventListener('click', () => changeArchives(false));

async function changeArchives(enabled) {
  if (running || downloadingUpdate || launchState !== 'idle') { syncHeroActions(); return; }
  launchState = enabled ? 'packing' : 'unpacking';
  archiveProgress = '';
  syncHeroActions();
  banner('');
  try {
    const r = await api().optimize_archives(enabled, info.game);
    if (r.error) { banner(r.error); await refreshInfo(); return; }
    await pollLaunch();
  } catch (err) {
    banner(String(err));
    await refreshInfo();
  }
}

function syncHeroActions() {
  const installed = Boolean(info.af_installed);
  const stale = installed && Boolean(info.af_stale);
  const busy = running || downloadingUpdate || launchState !== 'idle';
  show('act-launch', installed);
  const launchBtn = $('act-launch');
  const installBtn = $('act-install');
  const labels = {
    idle: L.launchCta,
    packing: L.archivePacking,
    unpacking: L.archiveRestoring,
    mounting: L.launchMounting,
    starting: L.launchStarting,
    running: L.launchRunning,
    restoring: L.launchRestoring,
  };
  if (stale) labels.idle = L.launchUpdateCta;
  launchBtn.textContent = labels[launchState] || labels.idle;
  launchBtn.disabled = busy || !info.game;
  installBtn.textContent = installed ? L.heroUpdateCta : L.heroCta;
  installBtn.className = installed ? 'ghost hero-cta' : 'primary hero-cta';
  $('hero-hint').textContent = stale ? L.heroHintStale : installed ? L.heroHintInstalled : L.heroHintNew;
  if (info.archives && info.archives.count && !stale) $('hero-hint').textContent = L.archiveHint;
  syncArchives(busy);
  setActionButtonsDisabled(busy);
  $('pick-game').disabled = busy;
}

function renderCrashBanner() {
  const c = info.recent_crash;
  show('crash-banner', Boolean(c));
  if (!c) return;
  $('crash-message').textContent = fmt(L.crashPrompt, c.time, c.file);
}

function localize() {
  L = info.texts;
  document.documentElement.lang = info.lang;
  document.title = L.title;
  const ch = info.channel || (/-build\./.test(info.build || '') ? 'debug' : 'stable');
  document.documentElement.dataset.channel = ch;
  for (const e of document.querySelectorAll('[data-t]')) {
    if (L[e.dataset.t] !== undefined) e.textContent = L[e.dataset.t];
  }
  for (const e of document.querySelectorAll('[data-ph]')) {
    if (L[e.dataset.ph] !== undefined) e.placeholder = L[e.dataset.ph];
  }
  const pick = $('lang');
  if (pick.options.length !== info.languages.length) {
    pick.replaceChildren(...info.languages.map((x) => { const o = el('option', x.name); o.value = x.code; return o; }));
  }
  pick.value = info.lang;
  $('build').textContent = info.build;
  $('channel-select').value = ch;
  $('update-status').textContent = updateStatusKey ? (L[updateStatusKey] || '') : '';
  if (closeBlockedShown) banner(L.closeBlocked);
  syncWindowButtons();
  syncGameBar();
  syncHeroActions();
  renderCrashBanner();
  renderTaskHeader();
  renderUpdate();
  if (fb) renderFeedback();
  workshop.localize();
}

// ---------------------------------------------------------------- views

function view(name, refreshLogs = false) {
  for (const b of document.querySelectorAll('.tab')) b.classList.toggle('on', b.dataset.view === name);
  show('view-menu', name === 'menu');
  workshop.show(name);
  show('view-feedback', name === 'feedback');
  if (name === 'feedback' && (refreshLogs || !fb || (info.recent_crash && info.recent_crash.key !== fb.crashKey))) {
    collectFeedback();
  }
}

function banner(text) {
  $('banner').textContent = text || '';
  show('banner', Boolean(text));
}

let updateOffer = null;
let downloadingUpdate = false;
let updateOpened = false;
let updateError = '';
let updateStatusKey = '';
let closeBlockedShown = false;

function setActionButtonsDisabled(disabled) {
  $('archive-toggle').disabled = disabled || launchState !== 'idle' || !info.archives || !info.archives.total;
  for (const b of document.querySelectorAll('[data-mode]')) b.disabled = disabled;
}

function renderUpdate() {
  show('installer-update', Boolean(updateOffer));
  if (!updateOffer) return;
  const message = downloadingUpdate ? L.updateDownloading : L.updateOffer;
  const chLabel = updateOffer.channel === 'debug' ? L.channelDebug : L.channelStable;
  $('update-message').textContent = updateOpened ? L.updateOpened : fmt(message, updateOffer.build, kb(updateOffer.size), chLabel);
  $('update-now').textContent = L.updateNow;
  $('update-now').disabled = running || downloadingUpdate;
  show('update-now', !updateOpened);
  $('update-later').disabled = downloadingUpdate;
  $('update-later').textContent = updateOpened ? L.dismiss : L.updateLater;
  $('update-error').textContent = updateError;
  show('update-error', Boolean(updateError));
}

async function checkInstallerUpdate(channelOverride, showUpToDate) {
  const statusEl = $('update-status');
  const btn = $('check-update');
  if (showUpToDate) {
    updateStatusKey = 'checkingUpdate';
    statusEl.textContent = L.checkingUpdate;
    btn.disabled = true;
  }
  try {
    const offer = await api().installer_update_check(channelOverride || '');
    if (offer && offer.available) {
      updateOffer = offer;
      updateOpened = false;
      updateError = '';
      updateStatusKey = '';
      statusEl.textContent = '';
      renderUpdate();
    } else if (showUpToDate) {
      updateStatusKey = 'upToDate';
      statusEl.textContent = L.upToDate;
    }
  } catch {
    if (showUpToDate) {
      updateStatusKey = '';
      statusEl.textContent = '';
    }
  } finally {
    btn.disabled = running || downloadingUpdate;
  }
}

$('update-later').addEventListener('click', () => {
  if (!downloadingUpdate) {
    updateOffer = null;
    renderUpdate();
  }
});
$('update-now').addEventListener('click', async () => {
  if (!updateOffer || downloadingUpdate || updateOpened || running) return;
  downloadingUpdate = true;
  updateError = '';
  renderUpdate();
  setActionButtonsDisabled(true);
  const failure = L.updateFailed;
  try {
    const result = await api().installer_update_download();
    if (result && result.path) updateOpened = true;
    else updateError = result && result.error || failure;
  } catch (error) {
    updateError = error.message || failure;
  } finally {
    downloadingUpdate = false;
    renderUpdate();
    setActionButtonsDisabled(running);
  }
});

// ---------------------------------------------------------------- task console

let next = 0;
let outText = '';
let pendingCR = false;
let polling = null;
let running = false;
let currentTaskMode = '';
let lastTaskCode = null;
let taskStageDone = 0;
let taskStageTotal = 0;
let taskStageName = '';
let abortArmed = false;
let abortTimer = null;

function parseStageProgress(chunk) {
  const re = /\[time\s+(\d+)\/(\d+)\]\s*([^：:\r\n]+)/g;   // installer.py StageClock.lap's fixed marker
  let m;
  let updated = false;
  while ((m = re.exec(chunk)) !== null) {
    taskStageDone = Number(m[1]);
    taskStageTotal = Number(m[2]);
    taskStageName = m[3].trim();
    updated = true;
  }
  if (updated) renderTaskProgress();
}

function feed(text) {
  parseStageProgress(text);
  let s = (pendingCR ? '\r' : '') + text;
  pendingCR = s.endsWith('\r');
  if (pendingCR) s = s.slice(0, -1);
  s = s.replace(/\r\n/g, '\n');
  const parts = s.split('\r');
  outText += parts[0];
  for (const part of parts.slice(1)) outText = outText.slice(0, outText.lastIndexOf('\n') + 1) + part;
  if (outText.length > 2000000) outText = outText.slice(-1500000);
  const out = $('out');
  const atEnd = out.scrollTop + out.clientHeight >= out.scrollHeight - 30;
  out.textContent = outText;
  if (atEnd) out.scrollTop = out.scrollHeight;
  const last = outText.slice(outText.lastIndexOf('\n') + 1);
  $('answer-text').type = new RegExp(L.passwordRe || 'password', 'i').test(last) ? 'password' : 'text';
}

async function startTask(mode) {
  if (downloadingUpdate) return;
  const r = await api().start_task(mode);
  if (r.error) { banner(r.error); return; }
  invalidatePreview();
  banner('');
  closeBlockedShown = false;
  next = 0; outText = ''; pendingCR = false;
  currentTaskMode = mode;
  lastTaskCode = null;
  taskStageDone = 0;
  taskStageTotal = 0;
  taskStageName = '';
  abortArmed = false;
  clearTimeout(abortTimer);
  $('out').textContent = '';
  $('task-led').className = 'task-led';
  show('home', false);
  show('task', true);
  setRunning(true);
  renderTaskHeader();
  $('answer-text').focus();
  poll();
}

function setRunning(on) {
  running = on;
  if (!on) {
    abortArmed = false;
    clearTimeout(abortTimer);
  }
  show('task-cancel', on);
  $('task-cancel').disabled = !on;
  renderTaskHeader();
  for (const id of ['answer-text', 'end-input']) $(id).disabled = !on;
  $('answer').querySelector('button[type=submit]').disabled = !on;
  $('task-back').disabled = on;
  setActionButtonsDisabled(on);
  $('pick-game').disabled = on;
  renderUpdate();
}

async function poll() {
  clearTimeout(polling);
  const r = await api().task_output(next);
  if (r.text) feed(r.text);
  next = r.next;
  if (r.close_blocked && r.running) {
    closeBlockedShown = true;
    banner(L.closeBlocked);
  }
  if (r.running) { polling = setTimeout(poll, 200); return; }
  lastTaskCode = r.code;
  closeBlockedShown = false;
  setRunning(false);
  banner('');
  $('task-led').className = r.code === 0 ? 'task-led done' : 'task-led err';
  const thenLaunch = launchAfterInstall;
  launchAfterInstall = false;
  await refreshInfo();
  if (thenLaunch && r.code === 0) {
    if (info.af_stale) banner(L.staleAfterInstall);
    else { show('task', false); show('home', true); await launchAllForces(); }
  }
}

async function refreshInfo() {
  info = { ...info, ...(await api().info()) };
  launchState = info.launch_state || 'idle';
  syncGameBar();
  syncHeroActions();
  renderCrashBanner();
}

async function pollLaunch() {
  clearTimeout(launchPollTimer);
  const r = await api().launch_status();
  archiveProgress = (r && r.progress) || '';
  launchState = (r && r.state) || 'idle';
  if (launchState === 'idle' || launchState === 'restoring') invalidatePreview();
  if (r && r.error) banner(r.error);
  if (launchState !== 'idle') {
    syncHeroActions();
    launchPollTimer = setTimeout(pollLaunch, 800);
  } else {
    closeBlockedShown = false;
    await refreshInfo();
  }
}

// The installed build is not this installer's (the launcher downloaded a new one, nobody installed it): install
// first, then launch once the backend sees this build in the game (poll).
let launchAfterInstall = false;

$('act-launch').addEventListener('click', async () => {
  if (running || downloadingUpdate || launchState !== 'idle') return;
  if (info.af_stale) {
    launchAfterInstall = true;
    await startTask('install');
    if (!running) launchAfterInstall = false;
    return;
  }
  await launchAllForces();
});

async function launchAllForces() {
  banner('');
  const r = await api().launch_allforces();
  if (r && r.error) { banner(r.error); return; }
  invalidatePreview();
  launchState = (r && r.state) || 'mounting';
  syncHeroActions();
  pollLaunch();
}

for (const btn of document.querySelectorAll('[data-mode]')) {
  btn.addEventListener('click', () => startTask(btn.dataset.mode));
}
$('act-feedback').addEventListener('click', () => view('feedback'));
let crashPrefix = '';
$('crash-report').addEventListener('click', () => {
  const c = info.recent_crash;
  const note = $('fb-note');
  if (c && (!note.value.trim() || note.value === crashPrefix)) {
    crashPrefix = fmt(L.crashNotePrefix, c.time);
    note.value = crashPrefix;
  }
  // The player may already have opened Feedback before this crash.
  // Keep the draft and screenshots but show a new archive for review.
  view('feedback', true);
});
$('crash-dismiss').addEventListener('click', async () => {
  const c = info.recent_crash;
  info.recent_crash = null;
  renderCrashBanner();
  if (c && c.key) await api().dismiss_crash(c.key);
});

$('answer').addEventListener('submit', async (ev) => {
  ev.preventDefault();
  const input = $('answer-text');
  const r = await api().task_input(input.value, input.type === 'password');
  if (r.error) banner(r.error);
  input.value = '';
  input.type = 'text';
});
$('end-input').addEventListener('click', () => api().task_end_input());
$('task-cancel').addEventListener('click', async () => {
  if (!running) return;
  if (!abortArmed) {
    abortArmed = true;
    $('task-cancel').textContent = L.abortConfirm;
    clearTimeout(abortTimer);
    abortTimer = setTimeout(() => {
      abortArmed = false;
      $('task-cancel').textContent = L.abortTask;
    }, 4500);
    return;
  }
  abortArmed = false;
  clearTimeout(abortTimer);
  $('task-cancel').disabled = true;
  await api().task_cancel();
});
$('task-back').addEventListener('click', () => { show('task', false); show('home', true); });

// ---------------------------------------------------------------- feedback

let fb = null;
let fbBusy = false;
let shots = [];

function feedbackBusy(on) {
  fbBusy = on;
  $('crash-report').disabled = on;
  for (const e of document.querySelectorAll('#fb button, #fb select, #fb textarea, #fb input')) e.disabled = on;
  if (!on) $('fb-add-shot').disabled = shots.length >= (fb ? fb.limits.shots : 4);
}

function invalidatePreview() {
  if (!fb) return;
  // Keep the note and selected pictures. A new collection needs its own review.
  fb = null;
  show('fb', false);
  show('fb-retry', true);
}

async function collectFeedback() {
  if (fbBusy) return;
  feedbackBusy(true);
  fb = null;
  show('fb', false); show('fb-error', false); show('fb-busy', true); show('fb-done', false);
  show('fb-retry', false);
  try {
    const crashKey = info.recent_crash ? info.recent_crash.key : '';
    const r = await api().feedback_prepare(crashKey);
    if (r.error) {
      $('fb-error').textContent = r.error;
      show('fb-error', true);
      show('fb-retry', true);
      return;
    }
    fb = { ...r, crashKey };
    renderFeedback();
    show('fb', true);
  } finally {
    feedbackBusy(false);
    show('fb-busy', false);
  }
}

function renderFeedback() {
  $('fb-version').textContent = fb.version;
  $('fb-client').textContent = fb.client;
  $('fb-machine').textContent = fb.machine;
  $('fb-logs').textContent = fb.logs_name;
  $('fb-logs-size').textContent = kb(fb.logs_size);
  show('fb-dump-warning', Boolean(info.recent_crash && info.recent_crash.key !== fb.included_crash));
  const table = $('fb-entries');
  table.replaceChildren();
  for (const [name, size] of fb.entries) {
    const tr = el('tr');
    tr.append(el('td', name), el('td', kb(size)));
    table.append(tr);
  }
  $('fb-shot-limit').textContent = fmt(L.fbShotLimit, fb.limits.shots);
  renderShots();
  const acct = fb.account;
  show('fb-tester', Boolean(acct) || $('fb-as-tester').checked);
  show('fb-login', !acct);
  if (acct) {
    $('fb-as-tester-label').textContent = fmt(L.fbAsTester, acct.user);
    const sel = $('fb-case');
    const selected = sel.options.length && sel.selectedIndex < 0 ? null : sel.value;
    sel.replaceChildren(el('option', L.fbOther));
    sel.firstChild.value = '';
    for (const c of acct.cases) {
      const o = el('option', `#${c.id} ${c.title}`);
      o.value = String(c.id);
      sel.append(o);
    }
    if (selected === null) sel.selectedIndex = -1;
    else if (selected) sel.value = selected;   // a closed case must be reselected before sending
    const res = $('fb-result');
    const result = res.value;
    res.replaceChildren();
    for (const [k, v] of Object.entries(L.results)) { const o = el('option', v); o.value = k; res.append(o); }
    if (result) res.value = result;
    $('fb-account-error').textContent = acct.error || '';
    show('fb-account-error', Boolean(acct.error));
    syncTester();
  }
}

function syncTester() { show('fb-tester-fields', $('fb-as-tester').checked); }

function renderShots() {
  const list = $('fb-shots');
  list.replaceChildren();
  shots.forEach((s, i) => {
    const li = el('li');
    const rm = el('button', L.fbRemove, 'ghost');
    rm.addEventListener('click', () => { shots.splice(i, 1); renderShots(); });
    li.append(el('span', s.name), el('span', kb(s.size), 'muted'), rm);
    list.append(li);
  });
  $('fb-add-shot').disabled = shots.length >= (fb ? fb.limits.shots : 4);
}

$('fb-add-shot').addEventListener('click', async () => {
  const r = await api().feedback_add_screenshots(shots.map((s) => s.path));
  if (r.error) { $('fb-error').textContent = r.error; show('fb-error', true); return; }
  show('fb-error', false);
  shots = r.shots;
  renderShots();
});
$('fb-open').addEventListener('click', async () => {
  if (!fb || fbBusy) return;
  const r = await api().feedback_show_logs(fb.preview);
  if (r.error) { $('fb-error').textContent = r.error; show('fb-error', true); }
});
$('fb-retry').addEventListener('click', () => collectFeedback());
$('fb-refresh').addEventListener('click', () => collectFeedback());
$('fb-again').addEventListener('click', () => collectFeedback());
$('fb-as-tester').addEventListener('change', syncTester);
$('fb-login-form').addEventListener('submit', async (ev) => {
  ev.preventDefault();
  const r = await api().account_login($('fb-user').value, $('fb-password').value);
  if (r.error) { $('fb-error').textContent = r.error; show('fb-error', true); return; }
  $('fb-password').value = '';
  collectFeedback();
});
$('fb-send').addEventListener('click', async () => {
  if (!fb || fbBusy) return;
  const asTester = $('fb-as-tester').checked;
  if (asTester && (!fb.account || $('fb-case').selectedIndex < 0 || $('fb-result').selectedIndex < 0)) {
    $('fb-error').textContent = L.fbConfirmTester;
    show('fb-error', true);
    return;
  }
  const note = $('fb-note').value.trim();
  if (!note) { $('fb-error').textContent = L.fbNeedNote; show('fb-error', true); return; }
  const btn = $('fb-send');
  feedbackBusy(true);
  btn.textContent = L.fbSending;
  show('fb-error', false);
  let r;
  try {
    r = await api().feedback_send(note, shots.map((s) => s.path), asTester,
      asTester ? $('fb-case').value : '', asTester ? $('fb-result').value : 'new', fb.preview);
  } finally {
    feedbackBusy(false);
    btn.textContent = L.fbSend;
  }
  if (r.error) { $('fb-error').textContent = r.error; show('fb-error', true); return; }
  show('fb-retry', false);
  $('fb-sent').textContent = fmt(L.fbSent, r.id);
  show('fb-done', true);
  $('fb-note').value = '';
  shots = [];
  fb = null;   // sent: the next one gathers the logs again
  show('fb', false);
  await refreshInfo();   // a missing dump or newer crash still has its prompt
});

// ---------------------------------------------------------------- start

for (const b of document.querySelectorAll('.tab')) b.addEventListener('click', () => view(b.dataset.view));
$('lang').addEventListener('change', async () => {
  const r = await api().set_language($('lang').value);
  if (!r.error) { info = r; localize(); }
});
$('channel-select').addEventListener('change', () => {
  if (running || downloadingUpdate) return;
  const target = $('channel-select').value;
  document.documentElement.dataset.channel = target;
  void checkInstallerUpdate(target, true);
});
$('check-update').addEventListener('click', () => {
  if (running || downloadingUpdate) return;
  void checkInstallerUpdate($('channel-select').value, true);
});
$('win-min').addEventListener('click', () => api().window_minimize());
$('win-max').addEventListener('click', async () => {
  const r = await api().window_toggle_maximize();
  if (r) {
    document.body.classList.toggle('maximized', Boolean(r.maximized));
    syncWindowButtons();
  }
});
$('win-close').addEventListener('click', async () => {
  const r = await api().window_close();
  if (r && r.blocked) {
    closeBlockedShown = true;
    banner(launchState !== 'idle' ? L.launchCloseBlocked : L.closeBlocked);
  }
});
$('titlebar').addEventListener('dblclick', async (ev) => {
  if (ev.target.closest('button, select, input')) return;
  const r = await api().window_toggle_maximize();
  if (r) {
    document.body.classList.toggle('maximized', Boolean(r.maximized));
    syncWindowButtons();
  }
});
$('pick-game').addEventListener('click', async () => {
  const r = await api().pick_game();
  if (r.error) { banner(r.error); return; }
  banner('');
  invalidatePreview();
  await refreshInfo();
});

window.addEventListener('pywebviewready', async () => {
  info = await api().info();
  launchState = info.launch_state || 'idle';
  localize();
  view('menu');
  if (launchState !== 'idle') pollLaunch();
  void checkInstallerUpdate();
});
