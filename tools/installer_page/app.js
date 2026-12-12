// The installer window's page (tools/installer_ui.py). Every call goes through pywebview's js_api bridge
// (window.pywebview.api.*, each returning a Promise of plain JSON; a failure is {error}). Text from the installer's
// output, the test site's case titles and file names is shown as text only (textContent), never as HTML.
'use strict';

const T = {
  zh: {
    tabMaps: '地图编辑器', tabConfig: '模组设置',
    title: 'EDF6 全军出击启动器', channelStable: '正式版', channelDebug: '测试版',
    game: '游戏目录', gameFound: '已定位', gameMissing: '未自动找到，请手动选择', noGame: '尚未选择 EDF6 游戏根目录', pickGame: '更改游戏目录',
    updateOffer: '发现新版（{2}）：{0}（{1}）', updateNow: '立即更新并重启', updateLater: '稍后', dismiss: '关闭提示',
    updateDownloading: '正在 12 线程分片下载并校验 {0}（{1}）……', updateOpened: '新版已启动。', updateFailed: '更新失败，可重试。',
    checkUpdate: '检查更新', checkingUpdate: '检查中……', upToDate: '已是最新',
    crashPrompt: '检测到近期游戏崩溃（{0} · {1}），建议上传崩溃报告帮助我们定位修复。',
    crashReport: '一键上传崩溃报告', crashDismiss: '忽略', crashNotePrefix: '游戏崩溃报告（{0}）：',
    tabMenu: '安装管理', tabFeedback: '反馈问题', back: '返回主页', send: '发送', endInput: '结束输入（取消）',
    abortTask: '中止任务', abortConfirm: '再次点击确认中止',
    progressStage: '整体进度 · 已完成 {0} / {1} 阶段（{2}）', progressRunning: '整体进度 · 正在执行……',
    progressDone: '整体进度 · 全部完成', progressFailed: '整体进度 · 已停止',
    winMin: '最小化', winMax: '最大化', winRestore: '还原', winClose: '关闭',
    answerPh: '安装器提问时在这里输入，回车发送', answerHelp: '提示「直接回车」时可直接发送空行；「结束输入」等于对之后所有提问直接取消。',
    running: '运行中……', done: '已完成', failed: '未完成（退出码 {0}）', busy: '已有任务在运行，等它结束再开新的。',
    closeBlocked: '任务还在运行，结束后才能关闭窗口（安装中途关闭会留下一半写入）。',
    heroKicker: 'MOD 部署', heroTitle: '安装 / 更新全军出击',
    heroDesc: '独立目录隔离安装：平时从 Steam 直接启动仍保持原版或你原有的其他 Mod；点本启动器才会挂载并启动全军出击。',
    heroItem1: '全军出击独立存放在 \\Mods-AllForces\\，不覆盖原版 \\Mods\\',
    heroItem2: '完整包含插件、模型、地图资产并自动同步最新版 EDF6Coop',
    heroItem3: '从本启动器启动全军出击，退出游戏后自动还原原版目录',
    launchCta: '启动全军出击', launchMounting: '正在挂载全军出击……', launchStarting: '正在通过 Steam 启动……',
    launchRunning: '全军出击运行中（退出后自动还原）', launchRestoring: '正在还原原版目录……',
    heroCta: '立即安装全军出击', heroUpdateCta: '更新 / 修复安装',
    heroHintInstalled: '绿色按钮 = 启动全军出击；Steam 直接启动 = 原版 + 原有 Mod。',
    heroHintNew: '请先关闭游戏。缺少 EDF4.1 素材时会自动下载约 3.5 GB，系统盘需预留 8 GB。',
    launchUpdateCta: '更新并启动全军出击',
    heroHintStale: '游戏里装的还是旧版本：本安装器的新内容还没装进游戏。点左侧绿色按钮会先安装这一版，装好后自动启动。',
    staleAfterInstall: '安装结束了，但游戏里的插件仍不是本安装器这一版，没有启动游戏：看上面的输出。',
    launchCloseBlocked: '全军出击正在运行中，请先退出游戏（退出后启动器会自动还原原版目录，再关闭窗口）。',
    checkTitle: '检查安装状态', checkDesc: '只读核对插件与文件是否完整，不改动任何文件。', checkBtn: '运行检查',
    fbCardTitle: '反馈问题 / 上传日志', fbCardDesc: '遇到崩溃或异常？自动打包运行日志并可附带截图提交。', fbCardBtn: '提交报告',
    uninstallTitle: '卸载全军出击', uninstallDesc: '移除已安装的插件，并可选清理呼叫武器与生成的模型。', uninstallBtn: '卸载…',
    modes: { install: '安装 / 更新', uninstall: '卸载全军出击', check: '检查安装状态' },
    fbIntro: '反馈会自动带上你的日志和环境信息，只有开发者能看到。发送前请确认附带内容。',
    fbCollecting: '正在收集日志……', fbWhat: '附带的环境信息', fbVersion: '安装器版本', fbSystem: '系统与游戏',
    fbMachine: '机器 ID', fbMachineHelp: 'Windows MachineGuid 加盐后的 SHA-256，不上传原值；仅用于防刷限频（每小时 20 次）。',
    fbFiles: '附带的日志文件', fbOpen: '打开查看', fbRefresh: '重新收集', fbInside: '压缩包里的文件',
    fbShotsTitle: '附带截图（可选）', fbAddShot: '添加截图',
    fbShotLimit: '最多 {0} 张，附上能看出问题的画面', fbRemove: '移除', fbNote: '问题描述', fbNotePh: '遇到了什么问题？怎么复现？（一句话也行）',
    fbAsTester: '以测试员 {0} 的身份发送（可选测试用例）', fbCase: '测试用例', fbOther: '其它 / 新问题', fbResult: '结果',
    results: { new: '发现新问题', fail: '还有问题', pass: '修好了', info: '只是补充信息' },
    fbLogin: '测试员登录（可选）', fbUser: '账号', fbPassword: '密码', fbLoginBtn: '登录',
    fbSend: '发送反馈', fbSending: '发送中……', fbSent: '已发送（#{0}），谢谢！', fbNeedNote: '请写一句说明。', fbAgain: '再反馈一条',
  },
  en: {
    tabMaps: 'Map editor', tabConfig: 'Settings',
    title: 'EDF6 All Forces Launcher', channelStable: 'STABLE', channelDebug: 'DEBUG',
    game: 'Game folder', gameFound: 'Ready', gameMissing: 'Not detected automatically', noGame: 'Select your EDF6 installation folder', pickGame: 'Change folder',
    updateOffer: 'Update available ({2}): {0} ({1})', updateNow: 'Update & Restart', updateLater: 'Later', dismiss: 'Dismiss',
    updateDownloading: 'Downloading & verifying {0} ({1})…', updateOpened: 'The new version is open.', updateFailed: 'Update failed. You can retry.',
    checkUpdate: 'Check updates', checkingUpdate: 'Checking…', upToDate: 'Up to date',
    crashPrompt: 'Recent game crash detected ({0} · {1}). Please send a crash report to help us fix it.',
    crashReport: 'Send crash report', crashDismiss: 'Dismiss', crashNotePrefix: 'Game crash report ({0}): ',
    tabMenu: 'Deployment', tabFeedback: 'Report a problem', back: 'Back to home', send: 'Send', endInput: 'End input (cancel)',
    abortTask: 'Abort', abortConfirm: 'Click again to abort',
    progressStage: 'Overall progress · {0} / {1} stages ({2})', progressRunning: 'Overall progress · Running…',
    progressDone: 'Overall progress · Complete', progressFailed: 'Overall progress · Stopped',
    winMin: 'Minimize', winMax: 'Maximize', winRestore: 'Restore', winClose: 'Close',
    answerPh: 'Type here when the installer asks; Enter sends', answerHelp: 'Where it says "just Enter" send an empty line; "End input" cancels all later prompts.',
    running: 'Running...', done: 'Completed', failed: 'Not finished (exit code {0})', busy: 'A task is running; wait for it to end first.',
    closeBlocked: 'A task is still running; the window closes once it ends (closing mid-install would leave it half written).',
    heroKicker: 'MOD DEPLOYMENT', heroTitle: 'Install / Launch All Forces',
    heroDesc: 'Isolated profile installation: launching from Steam keeps vanilla or your other mods intact; launch All Forces here whenever you want to play it.',
    heroItem1: 'Stored in \\Mods-AllForces\\ without overwriting your original \\Mods\\ folder',
    heroItem2: 'Includes all plugins, models, maps and auto-syncs latest EDF6Coop',
    heroItem3: 'Automatically restores your original \\Mods\\ folder when the game exits',
    launchCta: 'Launch All Forces', launchMounting: 'Mounting All Forces…', launchStarting: 'Launching via Steam…',
    launchRunning: 'All Forces running (auto-restores on exit)', launchRestoring: 'Restoring vanilla folder…',
    heroCta: 'Install All Forces', heroUpdateCta: 'Update / Repair',
    heroHintInstalled: 'Green button = Launch All Forces; Steam launch = Vanilla + your other mods.',
    heroHintNew: 'Close EDF6 first. Missing EDF4.1 assets download automatically (3.5 GB). Allow 8 GB on the system drive.',
    launchUpdateCta: 'Update & Launch All Forces',
    heroHintStale: "The game still has an older build installed: this installer's content is not in the game yet. The green button installs this build first, then launches.",
    staleAfterInstall: "The install ended, but the game's plugins are still not this installer's build, so the game was not launched: see the output above.",
    launchCloseBlocked: 'All Forces is currently running. Exit the game first so your original Mods folder is restored cleanly.',
    checkTitle: 'Check installation', checkDesc: 'Checks that plugins and assets are intact. Changes nothing.', checkBtn: 'Run check',
    fbCardTitle: 'Report a problem', fbCardDesc: 'Hit a crash or bug? Automatically bundles logs and optional screenshots.', fbCardBtn: 'Send a report',
    uninstallTitle: 'Uninstall mod', uninstallDesc: 'Remove installed plugins and optionally clean up call-in weapons and generated models.', uninstallBtn: 'Uninstall…',
    modes: { install: 'Install / update', uninstall: 'Uninstall mod', check: 'Check installation' },
    fbIntro: 'Feedback carries your logs and environment info; only developers can see it.',
    fbCollecting: 'Collecting logs...', fbWhat: 'Attached environment', fbVersion: 'Installer build', fbSystem: 'System and game',
    fbMachine: 'Machine id', fbMachineHelp: 'A salted SHA-256 of Windows\' MachineGuid, never the GUID itself; used only for rate limiting (20/hour).',
    fbFiles: 'Attached log archive', fbOpen: 'Open folder', fbRefresh: 'Recollect', fbInside: 'Files in the archive',
    fbShotsTitle: 'Screenshots (optional)', fbAddShot: 'Add screenshots',
    fbShotLimit: 'Attach up to {0} images that show the problem', fbRemove: 'Remove', fbNote: 'Description', fbNotePh: 'What went wrong? How to reproduce it? (a sentence will do)',
    fbAsTester: 'Send as tester {0} (pick a test case)', fbCase: 'Test case', fbOther: 'Something else / new problem', fbResult: 'Result',
    results: { new: 'Found a new problem', fail: 'Still broken', pass: 'Fixed', info: 'Just more information' },
    fbLogin: 'Tester login (optional)', fbUser: 'Account', fbPassword: 'Password', fbLoginBtn: 'Log in',
    fbSend: 'Send feedback', fbSending: 'Sending...', fbSent: 'Sent (#{0}). Thank you!', fbNeedNote: 'Please write a sentence about it.', fbAgain: 'Report another',
  },
};

let info = { lang: 'zh', build: '', game: '', modes: [] };
let L = T.zh;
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

function syncHeroActions() {
  const installed = Boolean(info.af_installed);
  const stale = installed && Boolean(info.af_stale);
  const busy = running || downloadingUpdate || launchState !== 'idle';
  show('act-launch', installed);
  const launchBtn = $('act-launch');
  const installBtn = $('act-install');
  const labels = {
    idle: L.launchCta,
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
  L = T[info.lang] || T.zh;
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
  $('lang').value = info.lang === 'en' ? 'en' : 'zh';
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

function view(name) {
  for (const b of document.querySelectorAll('.tab')) b.classList.toggle('on', b.dataset.view === name);
  show('view-menu', name === 'menu');
  workshop.show(name);
  show('view-feedback', name === 'feedback');
  if (name === 'feedback' && !fb && !fbBusy) collectFeedback();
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
  const re = /\[(?:耗时|time)\s+(\d+)\/(\d+)\]\s*([^：:\r\n]+)/g;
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
  $('answer-text').type = /密码|password/i.test(last) ? 'password' : 'text';
}

async function startTask(mode) {
  if (downloadingUpdate) return;
  const r = await api().start_task(mode);
  if (r.error) { banner(r.error); return; }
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
  launchState = (r && r.state) || 'idle';
  if (r && r.error) banner(r.error);
  syncHeroActions();
  if (launchState !== 'idle') {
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
  launchState = (r && r.state) || 'mounting';
  syncHeroActions();
  pollLaunch();
}

for (const btn of document.querySelectorAll('[data-mode]')) {
  btn.addEventListener('click', () => startTask(btn.dataset.mode));
}
$('act-feedback').addEventListener('click', () => view('feedback'));
$('crash-report').addEventListener('click', () => {
  const c = info.recent_crash;
  if (c && !$('fb-note').value.trim()) {
    $('fb-note').value = fmt(L.crashNotePrefix, c.time);
  }
  view('feedback');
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

async function collectFeedback() {
  fbBusy = true;
  show('fb', false); show('fb-error', false); show('fb-busy', true); show('fb-done', false);
  const r = await api().feedback_prepare();
  fbBusy = false;
  show('fb-busy', false);
  if (r.error) { $('fb-error').textContent = r.error; show('fb-error', true); return; }
  fb = r;
  renderFeedback();
  show('fb', true);
}

function renderFeedback() {
  $('fb-version').textContent = fb.version;
  $('fb-client').textContent = fb.client;
  $('fb-machine').textContent = fb.machine;
  $('fb-logs').textContent = fb.logs_name;
  $('fb-logs-size').textContent = kb(fb.logs_size);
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
  show('fb-tester', Boolean(acct));
  show('fb-login', !acct);
  if (acct) {
    $('fb-as-tester-label').textContent = fmt(L.fbAsTester, acct.user);
    const sel = $('fb-case');
    sel.replaceChildren(el('option', L.fbOther));
    sel.firstChild.value = '';
    for (const c of acct.cases) {
      const o = el('option', `#${c.id} ${c.title}`);
      o.value = String(c.id);
      sel.append(o);
    }
    const res = $('fb-result');
    res.replaceChildren();
    for (const [k, v] of Object.entries(L.results)) { const o = el('option', v); o.value = k; res.append(o); }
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
  const r = await api().feedback_show_logs();
  if (r.error) { $('fb-error').textContent = r.error; show('fb-error', true); }
});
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
  const note = $('fb-note').value.trim();
  if (!note) { $('fb-error').textContent = L.fbNeedNote; show('fb-error', true); return; }
  const btn = $('fb-send');
  btn.disabled = true;
  btn.textContent = L.fbSending;
  show('fb-error', false);
  const asTester = Boolean(fb.account) && $('fb-as-tester').checked;
  const r = await api().feedback_send(note, shots.map((s) => s.path), asTester,
    asTester ? $('fb-case').value : '', asTester ? $('fb-result').value : 'new');
  btn.disabled = false;
  btn.textContent = L.fbSend;
  if (r.error) { $('fb-error').textContent = r.error; show('fb-error', true); return; }
  $('fb-sent').textContent = fmt(L.fbSent, r.id);
  show('fb-done', true);
  $('fb-note').value = '';
  shots = [];
  fb = null;   // sent: the next one gathers the logs again
  info.recent_crash = null;
  renderCrashBanner();
  show('fb', false);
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
  fb = null;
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
