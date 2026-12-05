// The installer window's page (tools/installer_ui.py). Every call goes through pywebview's js_api bridge
// (window.pywebview.api.*, each returning a Promise of plain JSON; a failure is {error}). Text from the installer's
// output, the test site's case titles and file names is shown as text only (textContent), never as HTML.
'use strict';

const T = {
  zh: {
    title: 'EDF6 全军出击 安装器', game: '游戏目录：', noGame: '（没有自动找到）', pickGame: '选择游戏目录',
    updateOffer: '有新版安装器 {0}（{1}）', updateNow: '下载并打开新版', updateLater: '稍后', dismiss: '关闭提示',
    updateDownloading: '正在下载并校验 {0}（{1}）……', updateOpened: '新版安装器已打开。', updateFailed: '更新失败，可重试。',
    sharePackages: '下载页的主包 {0} · 模型包 {1}', shareRequires: '本地要求的模型包 {0}',
    shareAction: '打开整合包下载页', shareOpened: '整合包下载页已打开。', shareFailed: '下载页未能打开，可重试。',
    tabMenu: '安装与工具', tabFeedback: '反馈问题', back: '返回', send: '发送', endInput: '结束输入（取消）',
    answerPh: '安装器提问时在这里输入，回车发送', answerHelp: '和控制台菜单一样：提示「直接回车」时可以发送空行；「结束输入」等于对之后所有提问都直接回车取消。',
    running: '运行中……', done: '已完成', failed: '未完成（退出码 {0}）', busy: '已有任务在运行，等它结束再开新的。',
    closeBlocked: '任务还在运行，结束后才能关闭窗口（安装中途关闭会留下一半写入）。',
    modes: {
      install: ['安装 / 更新', '写入插件、呼叫武器、载具与地图（游戏需关闭）'],
      uninstall: ['卸载', '移除插件，可选移除呼叫武器与生成的模型（游戏需关闭）'],
      update: ['下载最新测试版', '从测试站下载最新测试包（需要测试员账号）'],
      check: ['检查安装状态', '只读检查，游戏开着也可以'],
      campaign: ['EDF5 实验战役', '安装或移除 EDF5 战役任务包（游戏需关闭）'],
      support: ['地图支援', '可呼叫单位、兵员武器、架数'],
      loadout: ['战前配置', '小队编组、每人兵种与颜色、坦克与战机挂载'],
    },
    fbIntro: '反馈会自动带上日志和下面列出的信息，只有开发者能看到。发送前请看清会上传哪些内容。',
    fbCollecting: '正在收集日志……', fbWhat: '会附带的信息', fbVersion: '安装器版本', fbSystem: '系统与游戏',
    fbMachine: '机器 ID', fbMachineHelp: 'Windows MachineGuid 加盐后的 SHA-256，不上传原值；只用来限制提交频率（每台电脑每小时 20 次）。',
    fbFiles: '会上传的文件', fbOpen: '打开查看', fbRefresh: '重新收集', fbInside: '压缩包里的文件', fbAddShot: '添加截图',
    fbShotLimit: '最多 {0} 张，合计不超过 {1} MB', fbRemove: '移除', fbNote: '说明', fbNotePh: '遇到了什么问题？怎么复现？（一句话也行）',
    fbAsTester: '以测试员 {0} 的身份发送（可选测试用例）', fbCase: '测试用例', fbOther: '其它 / 新问题', fbResult: '结果',
    results: { new: '发现新问题', fail: '还有问题', pass: '修好了', info: '只是补充信息' },
    fbLogin: '测试员登录（没有账号不用管，匿名发送即可）', fbUser: '账号', fbPassword: '密码', fbLoginBtn: '登录',
    fbSend: '发送反馈', fbSending: '发送中……', fbSent: '已发送（#{0}），谢谢！', fbNeedNote: '请写一句说明。', fbAgain: '再反馈一条',
  },
  en: {
    title: 'EDF6 All Forces installer', game: 'Game folder: ', noGame: '(not found automatically)', pickGame: 'Pick the game folder',
    updateOffer: 'Installer update available: {0} ({1})', updateNow: 'Download and open update', updateLater: 'Later', dismiss: 'Dismiss',
    updateDownloading: 'Downloading and verifying {0} ({1})…', updateOpened: 'The new installer is open.', updateFailed: 'Update failed. You can retry.',
    sharePackages: 'On the download page: main package {0} · model pack {1}', shareRequires: 'This installation requires model pack {0}',
    shareAction: 'Open package downloads', shareOpened: 'The package downloads page is open.', shareFailed: 'Could not open the downloads page. Try again.',
    tabMenu: 'Install & tools', tabFeedback: 'Report a problem', back: 'Back', send: 'Send', endInput: 'End input (cancel)',
    answerPh: 'Type here when the installer asks; Enter sends', answerHelp: 'As in the console menu: where it says "just Enter" an empty line can be sent; "End input" answers every later question with just Enter (cancel).',
    running: 'Running...', done: 'Done', failed: 'Not finished (exit code {0})', busy: 'A task is running; wait for it to end first.',
    closeBlocked: 'A task is still running; the window closes once it ends (closing mid-install would leave it half written).',
    modes: {
      install: ['Install / update', 'Write the plugins, call weapons, vehicles and maps (game closed)'],
      uninstall: ['Uninstall', 'Remove the plugins, optionally the call weapons and generated models (game closed)'],
      update: ['Download the newest test build', 'From the test site (needs a tester account)'],
      check: ['Check the install', 'Reads only; the game may be running'],
      campaign: ['EDF5 experimental campaign', 'Install or remove the EDF5 campaign pack (game closed)'],
      support: ['Map support', 'Callable units, crew weapons, aircraft counts'],
      loadout: ['Pre-battle loadouts', 'Squads, each soldier\'s class and colour, tank and jet stores'],
    },
    fbIntro: 'Feedback carries the logs and the information below; only the developers see it. Check what goes up before sending.',
    fbCollecting: 'Collecting the logs...', fbWhat: 'Sent along', fbVersion: 'Installer version', fbSystem: 'System and game',
    fbMachine: 'Machine id', fbMachineHelp: 'A salted SHA-256 of Windows\' MachineGuid, never the GUID itself; it only limits how often a computer can send (20 an hour).',
    fbFiles: 'Files that go up', fbOpen: 'Open to look', fbRefresh: 'Collect again', fbInside: 'Files in the zip', fbAddShot: 'Add screenshots',
    fbShotLimit: 'At most {0}, {1} MB together', fbRemove: 'Remove', fbNote: 'Note', fbNotePh: 'What went wrong? How to make it happen? (a sentence will do)',
    fbAsTester: 'Send as tester {0} (pick a test case)', fbCase: 'Test case', fbOther: 'Something else / new problem', fbResult: 'Result',
    results: { new: 'Found a new problem', fail: 'Still broken', pass: 'Fixed', info: 'Just more information' },
    fbLogin: 'Tester login (no account? never mind, it goes anonymously)', fbUser: 'Account', fbPassword: 'Password', fbLoginBtn: 'Log in',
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

function localize() {
  L = T[info.lang] || T.zh;
  document.documentElement.lang = info.lang;
  const ch = info.channel || (/-build\./.test(info.build || '') ? 'debug' : 'stable');
  document.documentElement.dataset.channel = ch;
  for (const e of document.querySelectorAll('[data-t]')) e.textContent = L[e.dataset.t];
  for (const e of document.querySelectorAll('[data-ph]')) e.placeholder = L[e.dataset.ph];
  $('lang').textContent = info.lang === 'zh' ? 'English' : '中文';
  $('build').textContent = info.build;
  if ($('channel-badge')) {
    $('channel-badge').textContent = ch === 'debug'
      ? (info.lang === 'zh' ? 'DEBUG // PUSH' : 'DEBUG // PUSH')
      : (info.lang === 'zh' ? '正式版 // STABLE' : 'STABLE');
  }
  $('game').textContent = info.game || L.noGame;
  if ($('game-dot')) $('game-dot').classList.toggle('missing', !info.game);
  renderModes();
  renderUpdate();
  if (fb) renderFeedback();
}

// ---------------------------------------------------------------- views

function view(name) {
  for (const b of document.querySelectorAll('.tab')) b.classList.toggle('on', b.dataset.view === name);
  show('view-menu', name === 'menu');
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

function renderUpdate() {
  show('installer-update', Boolean(updateOffer));
  if (!updateOffer) return;
  const shared = updateOffer.channel === 'share';
  if (shared) {
    const parts = [fmt(L.sharePackages, updateOffer.build, updateOffer.models)];
    if (updateOffer.requiredModels) parts.push(fmt(L.shareRequires, updateOffer.requiredModels));
    if (updateOpened) parts.push(L.shareOpened);
    $('update-message').textContent = parts.join(' · ');
  } else {
    const message = downloadingUpdate ? L.updateDownloading : L.updateOffer;
    $('update-message').textContent = updateOpened ? L.updateOpened : fmt(message, updateOffer.build, kb(updateOffer.size));
  }
  $('update-now').textContent = shared ? L.shareAction : L.updateNow;
  $('update-now').disabled = running || downloadingUpdate;
  show('update-now', !updateOpened);
  $('update-later').disabled = downloadingUpdate;
  $('update-later').textContent = updateOpened ? L.dismiss : L.updateLater;
  $('update-error').textContent = updateError;
  show('update-error', Boolean(updateError));
}

async function checkInstallerUpdate() {
  try {
    const offer = await api().installer_update_check();
    if (offer && offer.available) {
      updateOffer = offer;
      renderUpdate();
    }
  } catch {
    // Opening the installer offline still leaves every local operation available.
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
  for (const card of document.querySelectorAll('#modes .card')) card.disabled = true;
  const shared = updateOffer.channel === 'share';
  const failure = shared ? L.shareFailed : L.updateFailed;
  try {
    const result = await api().installer_update_download();
    if (result && (shared ? result.openedShare === true : result.path)) updateOpened = true;
    else updateError = result && result.error || failure;
  } catch (error) {
    updateError = error.message || failure;
  } finally {
    downloadingUpdate = false;
    renderUpdate();
    for (const card of document.querySelectorAll('#modes .card')) card.disabled = running;
  }
});

// ---------------------------------------------------------------- the console menu's items

let next = 0;
let outText = '';
let pendingCR = false;
let polling = null;
let running = false;

function renderModes() {
  const box = $('modes');
  box.replaceChildren();
  info.modes.forEach((mode, idx) => {
    const [title, desc] = L.modes[mode] || [mode, ''];
    const b = el('button', undefined, 'card');
    b.dataset.mode = mode;
    b.disabled = running || downloadingUpdate;
    b.append(el('span', String(idx + 1).padStart(2, '0') + ' // ' + mode.toUpperCase(), 'card-code'), el('b', title), el('span', desc));
    b.addEventListener('click', () => startTask(mode));
    box.append(b);
  });
}

// The output as a console shows it: a carriage return not followed by a line feed rewrites the line (progress).
function feed(text) {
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
  next = 0; outText = ''; pendingCR = false;
  $('out').textContent = '';
  $('task-title').textContent = (L.modes[mode] || [mode])[0];
  show('modes', false);
  show('task', true);
  setRunning(true);
  $('answer-text').focus();
  poll();
}

function setRunning(on) {
  running = on;
  $('task-state').textContent = on ? L.running : '';
  for (const id of ['answer-text', 'end-input']) $(id).disabled = !on;
  $('answer').querySelector('button[type=submit]').disabled = !on;
  $('task-back').disabled = on;
  for (const b of document.querySelectorAll('#modes .card')) b.disabled = on;
  $('pick-game').disabled = on;
  renderUpdate();
}

async function poll() {
  clearTimeout(polling);
  const r = await api().task_output(next);
  if (r.text) feed(r.text);
  next = r.next;
  if (r.close_blocked && r.running) banner(L.closeBlocked);
  if (r.running) { polling = setTimeout(poll, 200); return; }
  setRunning(false);
  banner('');
  $('task-state').textContent = r.code === 0 ? L.done : fmt(L.failed, r.code);
  refreshInfo();
}

async function refreshInfo() {
  info = { ...info, ...(await api().info()) };
  $('game').textContent = info.game || L.noGame;
}

$('answer').addEventListener('submit', async (ev) => {
  ev.preventDefault();
  const input = $('answer-text');
  const r = await api().task_input(input.value, input.type === 'password');
  if (r.error) banner(r.error);
  input.value = '';
  input.type = 'text';
});
$('end-input').addEventListener('click', () => api().task_end_input());
$('task-back').addEventListener('click', () => { show('task', false); show('modes', true); });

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
  $('fb-shot-limit').textContent = fmt(L.fbShotLimit, fb.limits.shots, Math.floor(fb.limits.shots_bytes / (1 << 20)));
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
  show('fb', false);
});

// ---------------------------------------------------------------- start

for (const b of document.querySelectorAll('.tab')) b.addEventListener('click', () => view(b.dataset.view));
$('lang').addEventListener('click', async () => {
  const r = await api().set_language(info.lang === 'zh' ? 'en' : 'zh');
  if (!r.error) { info = r; localize(); }
});
$('pick-game').addEventListener('click', async () => {
  const r = await api().pick_game();
  if (r.error) { banner(r.error); return; }
  banner('');
  info.game = r.game;
  $('game').textContent = info.game || L.noGame;
  fb = null;
});

window.addEventListener('pywebviewready', async () => {
  info = await api().info();
  localize();
  view('menu');
  void checkInstallerUpdate();
});
