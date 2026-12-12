// The map and settings tabs share the installer's local bridge and theme.
const workshop = (() => {
  const T = (zh, en) => !info.lang.startsWith('zh') ? en : zh;
  const maps = $('view-maps'), settings = $('view-config');
  const box = (cls, ...kids) => {
    const b = el('div', undefined, cls);
    b.append(...kids);
    return b;
  };
  const btn = (text, run, cls = 'ghost') => {
    const b = el('button', text, cls);
    b.type = 'button';
    b.onclick = run;
    return b;
  };
  const input = (value, label, type = 'text') => {
    const f = el('input');
    f.type = type;
    f.value = value;
    f.placeholder = label;
    f.setAttribute('aria-label', label);
    return f;
  };
  const select = (options, value, title) => {
    const f = el('select');
    for (const [k, v] of Object.entries(options)) f.add(new Option(v, k));
    f.value = value;
    f.setAttribute('aria-label', title);
    return f;
  };
  const caption = (text, f) => {
    const l = el('label', text);
    l.append(f);
    return l;
  };
  const status = () => {
    const b = el('div', '', 'ws-status');
    b.setAttribute('role', 'status');
    return b;
  };
  const tell = (node, message, error = false) => {
    node.textContent = message;
    node.classList.toggle('bad', error);
  };
  async function request(action, payload = {}) {
    const result = await api().workshop(action, {game: info.game, ...payload});
    if (result.error) throw new Error(result.error);
    return result;
  }
  function confirmIn(root, text, run) {
    const shade = box('ws-shade');
    const ok = btn(T('确认', 'Confirm'), () => { shade.remove(); run(); }, 'primary');
    const close = btn(T('取消', 'Cancel'), () => shade.remove());
    shade.append(box('ws-confirm', el('p', text), box('ws-row', close, ok)));
    root.append(shade);
    close.focus();
  }

  // Settings. Keep drafts until an explicit reload, even when visiting another tab.
  const configState = new Map();
  let plugin = 'VehicleCrew', section = '', query = '', configBusy = false;
  function group(name) {
    if (/^(Commander|SupportPt|FrameRateCap|Language|HudScale|AutoSortiePrep|ViewDistance|Enabled)/.test(name)) return T('常用', 'General');
    if (/(Key|Button)$/.test(name)) return T('按键', 'Controls');
    if (/^(Support|Npc|Map|Room|Pvp)/i.test(name)) return T('支援与指挥', 'Command');
    if (/Jet|Heli|Pilot|Air|Flight|Carrier/i.test(name)) return T('航空', 'Air');
    if (/Camera|View|Sight|Scope|Hud|DamageNumber|FirstPerson|Thermal/i.test(name)) return T('视角与界面', 'Camera & HUD');
    if (/^Gpu|Fx|Texture|Smoke|Effect|Terrain|Building|World|Light|Plume|Laser|Beam/i.test(name)) return T('画面与环境', 'World & FX');
    if (/Vehicle|Turret|Tank|Ground|Seat|Drive|Mech|Cruise/i.test(name)) return T('载具', 'Vehicles');
    return T('其他', 'Other');
  }
  async function configs(save = false, reload = false) {
    if (configBusy) return;
    const old = configState.get(plugin);
    if (!reload && !save && old) return configPage(old);
    const msg = status();
    configBusy = true;
    settings.replaceChildren(msg);
    tell(msg, T('正在读取配置…', 'Reading configuration…'));
    try {
      const c = await request('config', {plugin, changes: save ? old.changes : {}, revision: old?.revision || ''});
      c.changes = {};
      configState.set(plugin, c);
      configPage(c, save ? T('已保存，原文件已备份到同目录 .bak。', 'Saved. A .bak copy is beside the INI.') : '');
    } catch (e) {
      if (old) configPage(old, e.message, true);
      else {
        tell(msg, e.message, true);
        settings.append(btn(T('重新读取', 'Retry'), () => configs()));
      }
    } finally { configBusy = false; }
  }
  function configPage(c, message = '', failed = false) {
    const note = status(), search = input(query, T('搜索设置名称、说明…', 'Search names and descriptions…'), 'search');
    const pick = select({VehicleCrew: 'VehicleCrew', AutoTurret: 'AutoTurret'}, plugin, T('插件', 'Plugin'));
    const tabs = box('ws-groups'), rows = box('ws-options');
    const save = btn('', () => configs(true), 'primary');
    const reload = btn(T('重新载入', 'Reload'), () => {
      if (Object.keys(c.changes).length) confirmIn(settings, T('丢弃这个插件尚未保存的修改？', 'Discard unsaved changes for this plugin?'), () => configs(false, true));
      else configs(false, true);
    });
    if (!section && !query && plugin === 'VehicleCrew') section = T('常用', 'General');
    const update = () => {
      const n = Object.keys(c.changes).length;
      save.textContent = T('保存修改', 'Save') + ' · ' + n;
      save.disabled = !n;
    };
    const hint = T('按键初值只在首次安装时使用，已存档的键位请在游戏里改。启动项重启生效，生成项需重新安装。',
      'Change saved keyboard bindings in game. Startup settings need a restart. Generated resources need reinstalling.');
    tell(note, message || hint, failed);
    const changed = T('待保存', 'Pending');
    const list = () => {
      const term = query.trim().toLowerCase();
      const matches = c.items.filter(k => (k.name + ' ' + k.help + ' ' + k.en).toLowerCase().includes(term));
      const groups = [...new Set(matches.map(k => group(k.name)))];
      if (![...groups, changed, ''].includes(section)) section = '';
      tabs.replaceChildren(...['', ...groups, changed].map(g => {
        const b = btn(g || T('全部', 'All'), () => { section = g; list(); });
        b.classList.toggle('chosen', g === section);
        return b;
      }));
      const fragment = document.createDocumentFragment();
      for (const k of matches) {
        if (section === changed ? !(k.name in c.changes) : section && group(k.name) !== section) continue;
        const value = c.changes[k.name] ?? k.value;
        const options = k.choices ? Object.fromEntries(k.choices.map(v => [v, v])) :
          k.type === 'BOOL' ? {'1': T('开启', 'On'), '0': T('关闭', 'Off')} : null;
        if (options && !Object.hasOwnProperty.call(options, value)) options[value] = value;
        const field = options ? select(options, value, k.name) : input(value, k.name);
        const desc = !info.lang.startsWith('zh') && k.en ? k.en : k.help;
        const details = el('div', desc || k.name, 'ws-help');
        const def = btn(T('默认', 'Reset'), () => { field.value = k.default; field.oninput(); });
        def.title = k.default;
        const row = box('ws-option', box('ws-copy', el('strong', k.name), details), field, def);
        row.classList.toggle('edited', k.name in c.changes);
        field.oninput = () => {
          if (field.value === k.value) delete c.changes[k.name];
          else c.changes[k.name] = field.value;
          row.classList.toggle('edited', k.name in c.changes);
          tell(note, hint);
          update();
        };
        fragment.append(row);
      }
      if (!fragment.childNodes.length) fragment.append(el('p', T('没有匹配的配置项', 'No matching settings')));
      rows.replaceChildren(fragment);
      rows.scrollTop = 0;
    };
    pick.onchange = () => { plugin = pick.value; query = section = ''; configs(); };
    search.oninput = () => { query = search.value; section = ''; list(); };
    settings.replaceChildren(box('ws-row ws-top', pick, search, reload, save), note, box('ws-config', tabs, rows));
    list();
    update();
  }

  // Battle plan. All geometry stays in EDF world coordinates [x, height, z].
  const red = '#ff806d', green = '#50dfae', blue = '#64c9ff';
  const clone = value => JSON.parse(JSON.stringify(value));
  const color = w => w.side === 'enemy' ? red : green;
  const round = n => Math.round(n * 100) / 100;
  let catalog, scene, plan, canvas, terrain, heights, plot, side, waves, note, timeline, clock, play, siteSelect;
  let selected = -1, tool = 'pick', before = [], after = [], time = 0, playing = false, last = 0, dirty = false;
  let busy = false, zoom = 1, cx = 0, cz = 0, dragging = null, refs = true, filter = '', hover = '';
  let observer, coord, actions, undo, redo, summary, duration = 60, routeTool;
  const selectedWave = () => plan.waves[selected];
  const label = w => !info.lang.startsWith('zh') ? w.unit : catalog[w.side][w.unit];
  function snapshot() { return {plan: clone(plan), selected}; }
  function stash(s = snapshot()) {
    before.push(s);
    if (before.length > 60) before.shift();
    after = [];
    dirty = true;
  }
  function history(from, to) {
    if (!from.length) return;
    to.push(snapshot());
    ({plan, selected} = from.pop());
    dirty = true;
    tool = 'pick';
    render();
  }
  function edit(fn) {
    stash();
    fn();
    render();
  }
  function choose(i) {
    selected = i;
    tool = 'pick';
    filter = '';
    render();
  }
  function mode(name) {
    tool = name;
    for (const b of actions.querySelectorAll('[data-tool]')) b.classList.toggle('chosen', b.dataset.tool === name);
    canvas.style.cursor = name === 'pick' ? 'grab' : 'crosshair';
    if (routeTool) routeTool.classList.toggle('chosen', tool === 'route');
  }
  function planInfo() {
    let n = 0, allies = 0;
    duration = 60;
    for (const w of plan.waves) {
      if (w.side === 'enemy') n += w.count * w.repeat;
      else allies += w.count * w.repeat;
      const path = [w.pos, ...w.route];
      const travel = w.route.reduce((sum, p, i) => sum + Math.hypot(...p.map((v, k) => v - path[i][k])), 0);
      duration = Math.max(duration, w.at + (w.repeat - 1) * w.gap + Math.max(60, Math.ceil(travel / (10 * w.speed)) + 3));
    }
    summary.textContent = T('敌 ', 'Enemy ') + n + '   /   NPC ' + allies;
    summary.classList.toggle('bad', n + allies > 512);
    time = Math.min(time, duration);
    timeline.max = duration;
    undo.disabled = !before.length;
    redo.disabled = !after.length;
    $('ws-name').value = plan.title;
  }
  function render() {
    planInfo();
    waves.replaceChildren();
    const player = btn(T('玩家出生点', 'Player spawn'), () => choose(-1));
    player.classList.toggle('chosen', selected < 0);
    waves.append(player);
    const order = plan.waves.map((w, i) => ({w, i})).sort((a, b) => a.w.at - b.w.at);
    for (const {w, i} of order) {
      const b = btn('', () => { time = w.at; choose(i); });
      b.classList.toggle('chosen', i === selected);
      const symbol = el('b', w.side === 'npc' ? '■' : '◆');
      symbol.style.color = color(w);
      b.append(symbol, el('span', (i + 1) + ' · ' + label(w)), el('small', w.at + 's   ×' + w.count + (w.repeat > 1 ? '  ↻' + w.repeat : '')));
      waves.append(b);
    }
    if (!order.length) waves.append(el('p', T('选「怪物」或「NPC」，再点地图放置。', 'Choose Enemy or NPC, then click the map.')));
    inspector();
    mode(tool);
    draw();
  }
  function numberField(text, val, min, max, set, step = 1) {
    const f = input(val, text, 'number');
    Object.assign(f, {min, max, step});
    f.onchange = () => {
      if (!f.value || !f.checkValidity()) { f.value = val; return; }
      edit(() => set(Number(f.value)));
    };
    return caption(text, f);
  }
  function coords(p) {
    return box('ws-triple', ...['X', 'Y ↑', 'Z'].map((key, i) => numberField(key, p[i], -20000, 20000, n => p[i] = n, 'any')));
  }
  function inspector() {
    const scroll = side.scrollTop;
    const w = selectedWave();
    side.replaceChildren();
    routeTool = null;
    if (!w) {
      side.append(el('h3', T('玩家出生点', 'Player spawn')), coords(plan.player),
        el('p', T('拖动蓝色标记移动出生点。底图来自本机导航网格，浅色区域较高。多层地形请手动核对 Y 高度。',
          'Drag the blue marker. Lighter areas of the navigation mesh are higher. Check Y on multi-level maps.')));
      return;
    }
    const title = el('h3', (w.side === 'npc' ? 'NPC' : T('怪物', 'Enemy')) + '  /  ' + (selected + 1));
    title.style.color = color(w);
    const q = input(filter, T('搜索单位', 'Search units'), 'search');
    const kinds = select({}, '', T('单位', 'Unit'));
    const fill = () => {
      kinds.replaceChildren();
      for (const [k, name] of Object.entries(catalog[w.side])) {
        if (!(k + name).toLowerCase().includes(filter.toLowerCase())) continue;
        kinds.add(new Option(!info.lang.startsWith('zh') ? k : name, k));
      }
      kinds.value = w.unit;
      if (!kinds.value) kinds.add(new Option(T('选择单位', 'Select unit'), '', true, true), 0);
    };
    fill();
    q.oninput = () => { filter = q.value; fill(); };
    kinds.onchange = () => { if (kinds.value) edit(() => { w.unit = kinds.value; filter = ''; }); };
    const field = (t, key, min, max, step) => numberField(t, w[key], min, max, n => w[key] = n, step);
    routeTool = btn(T('画路线', 'Draw path'), () => mode(tool === 'route' ? 'pick' : 'route'));
    const pop = btn(T('撤末点', 'Pop'), () => edit(() => w.route.pop()));
    pop.disabled = !w.route.length;
    const copy = btn(T('复制波次', 'Duplicate'), () => edit(() => {
      const other = clone(w);
      other.at = Math.min(3600, w.at + w.gap);
      selected = plan.waves.push(other) - 1;
      time = other.at;
    }));
    copy.disabled = plan.waves.length >= 64;
    side.append(title, q, kinds, box('ws-pair', field(T('首波 / 秒', 'Start / s'), 'at', 0, 3600),
      field(T('每波数量', 'Units'), 'count', 1, w.side === 'npc' ? 12 : 64),
      field(T('波数', 'Waves'), 'repeat', 1, 20), field(T('间隔 / 秒', 'Gap / s'), 'gap', 1, 600),
      field(T('半径 / 米', 'Radius / m'), 'radius', 0, 150), field(T('行进倍率', 'Speed ×'), 'speed', .1, 3, .1)),
      coords(w.pos), box('ws-row', routeTool, pop, el('small', w.route.length + '/32')),
      box('ws-pair', copy, btn(T('删除波次', 'Delete'), remove, 'ghost danger-btn')));
    if (w.route.length) {
      side.append(el('small', T('拖动节点调整路径，右击删除节点。', 'Drag waypoints or right-click to delete.')));
      w.route.forEach((p, i) => {
        const d = el('details');
        d.append(el('summary', (i + 1) + '  ·  ' + p.join(' / ')), coords(p));
        side.append(d);
      });
    }
    side.scrollTop = scroll;
  }
  function remove() {
    if (selectedWave()) edit(() => { plan.waves.splice(selected, 1); selected = -1; tool = 'pick'; });
  }

  function prepareTerrain() {
    const t = scene.terrain;
    terrain = heights = null;
    if (!t.data) return;
    heights = new Int16Array(Uint8Array.from(atob(t.data), c => c.charCodeAt(0)).buffer);
    terrain = el('canvas');
    terrain.width = terrain.height = t.width;
    const ctx = terrain.getContext('2d'), pixels = ctx.createImageData(t.width, t.width);
    heights.forEach((y, i) => {
      if (y === -32768) return;
      const shade = Math.tanh((y / 10 - scene.player[1]) / 35) * 23;
      const edge = heights[i - 1] === -32768 || heights[i - t.width] === -32768 ? 23 : 0;
      pixels.data.set([23 + shade, 57 + shade + edge, 67 + shade + edge, 255], i * 4);
    });
    ctx.putImageData(pixels, 0, 0);
  }
  function fit() {
    const {x, z, step, width} = scene.terrain;
    const size = step * width || 1500;
    cx = terrain ? x + size / 2 : plan.player[0];
    cz = terrain ? z + size / 2 : plan.player[2];
    zoom = Math.max(.01, Math.min(canvas.clientWidth, canvas.clientHeight) * .94 / size);
    draw();
  }
  function focusArea() {
    // Expanded maps may have kilometres of empty terrain around the mission.
    const points = plan.waves.length ? [plan.player, ...plan.waves.flatMap(w => [w.pos, ...w.route])] :
      [plan.player, ...scene.refs.map(r => r.pos)];
    const xs = points.map(p => p[0]), zs = points.map(p => p[2]);
    const x = Math.min(...xs), z = Math.min(...zs), width = Math.max(...xs) - x, height = Math.max(...zs) - z;
    cx = x + width / 2; cz = z + height / 2;
    zoom = Math.max(.01, Math.min(canvas.clientWidth / Math.max(450, width + 180),
      canvas.clientHeight / Math.max(450, height + 180)) * .89);
    draw();
  }
  function screen(p) {
    return [canvas.clientWidth / 2 + (p[0] - cx) * zoom, canvas.clientHeight / 2 - (p[2] - cz) * zoom];
  }
  function world(x, y) {
    const wx = round(cx + (x - canvas.clientWidth / 2) / zoom), wz = round(cz - (y - canvas.clientHeight / 2) / zoom);
    const t = scene.terrain, ix = Math.round((wx - t.x) / t.step), iz = Math.round((wz - t.z) / t.step);
    let h = heights && ix >= 0 && iz >= 0 && ix < t.width && iz < t.width ? heights[iz * t.width + ix] : -32768;
    if (h === -32768) return [wx, null, wz];
    return [wx, round(h / 10 + .1), wz];
  }
  function position(e) {
    const r = canvas.getBoundingClientRect();
    return [e.clientX - r.left, e.clientY - r.top];
  }
  function referenceAt(x, y) {
    if (!refs) return null;
    return scene.refs.find(r => {
      const [a, b] = screen(r.pos);
      return Math.hypot(x - a, y - b) < 9;
    });
  }
  function inspectReference(ref) {
    const base = ref.unit.toLowerCase().replace(/_leader$/, '');
    const key = Object.keys(catalog[ref.side]).find(k => k.toLowerCase() === base);
    const unit = select(Object.fromEntries(Object.entries(catalog[ref.side]).map(([k, v]) =>
      [k, !info.lang.startsWith('zh') ? k : v])), key || '', T('使用单位', 'Unit to use'));
    if (!key) unit.add(new Option(T('请指定替代单位', 'Select a supported unit'), '', true, true), 0);
    const max = ref.side === 'npc' ? 12 : 64;
    const count = Math.min(max, Math.max(1, ref.count || 1));
    const adopt = btn(T('复制到当前时间', 'Copy at current time'), () => {
      if (!unit.value || plan.waves.length >= 64) return;
      edit(() => {
        const w = {side: ref.side, unit: unit.value, count, pos: clone(ref.pos), at: Math.min(3600, Math.floor(time)),
          radius: ref.area ? 25 : 12, repeat: 1, gap: 20, speed: 1, route: clone(ref.route.slice(0, 32))};
        selected = plan.waves.push(w) - 1;
        filter = ''; tool = 'pick';
      });
    });
    const check = () => { adopt.disabled = !unit.value || plan.waves.length >= 64; };
    unit.onchange = check;
    check();
    side.replaceChildren(el('h3', T('原版参考', 'Stock reference')), el('strong', ref.unit),
      el('p', (ref.area ? T('区域中心', 'Area centre') : T('刷新点', 'Spawn')) + ' · ' + ref.pos.join(' / ')),
      el('p', T('原数量 ', 'Count ') + (ref.count ?? '?') + T('，复制 ', ', copy ') + count +
        T(' 个，路径点 ', ' units, waypoints ') + Math.min(32, ref.route.length) + '/' + ref.route.length),
      unit, adopt, btn(T('返回', 'Back'), () => inspector()));
  }
  function hit(x, y) {
    const options = [{i: -1, p: plan.player}];
    plan.waves.forEach((w, i) => options.push({i, p: w.pos}));
    selectedWave()?.route.forEach((p, j) => options.push({i: selected, p, j}));
    return options.reverse().find(o => {
      const [a, b] = screen(o.p);
      return Math.hypot(a - x, b - y) < 11;
    });
  }
  function zoomAt(x, y, factor) {
    const [wx,, wz] = world(x, y);
    zoom = Math.max(.01, Math.min(15, zoom * factor));
    cx = wx - (x - canvas.clientWidth / 2) / zoom;
    cz = wz + (y - canvas.clientHeight / 2) / zoom;
    draw();
  }
  function begin(e) {
    if (busy || e.button > 1) return;
    const [x, y] = position(e), target = hit(x, y);
    if (e.button === 1 || (tool === 'pick' && !target) || e.shiftKey) {
      dragging = {x, y, cx, cz, pan: true, ref: e.button === 0 && !e.shiftKey ? referenceAt(x, y) : null};
    } else if (tool === 'pick' || (tool === 'route' && target?.j !== undefined)) {
      if (selected !== target.i) choose(target.i);
      dragging = {x, y, target, backup: snapshot()};
    } else {
      const p = world(x, y);
      if (Math.max(Math.abs(p[0]), Math.abs(p[2])) > 20000) return;
      if (p[1] === null) {
        p[1] = plan.player[1];
        tell(note, T('此处无导航高度，已沿用出生点高度，请核对 Y。', 'No nav surface. Check Y, currently set to player height.'), true);
      }
      if (tool === 'route') {
        if (selectedWave()?.route.length < 32) edit(() => selectedWave().route.push(p));
      } else if (plan.waves.length < 64) {
        edit(() => {
          const w = {side: tool, pos: p, unit: Object.keys(catalog[tool])[0], count: tool === 'enemy' ? 8 : 5,
            at: Math.min(3600, Math.floor(time)), repeat: 1, gap: 20, radius: 12, speed: 1, route: []};
          selected = plan.waves.push(w) - 1;
          filter = '';
          tool = 'pick';
        });
      } else tell(note, T('已达 64 个刷新点上限', 'Maximum 64 spawns'), true);
      return;
    }
    canvas.setPointerCapture(e.pointerId);
  }
  function move(e) {
    const [x, y] = position(e), p = world(x, y);
    const ref = referenceAt(x, y);
    hover = (ref ? ref.unit + (ref.count ? ' ×' + ref.count : '') + (ref.area ? T(' 区域', ' area') : '') + '   ·   ' : '') + 'X ' + p[0] + '  Y ' + (p[1] ?? '—') + '  Z ' + p[2];
    coord.textContent = hover;
    if (!dragging) return;
    const d = dragging;
    if (d.pan) {
      if (Math.hypot(x - d.x, y - d.y) > 3) d.ref = null;
      cx = d.cx - (x - d.x) / zoom;
      cz = d.cz + (y - d.y) / zoom;
    } else {
      if (Math.hypot(x - d.x, y - d.y) < 3 && !d.moved) return;
      if (Math.max(Math.abs(p[0]), Math.abs(p[2])) > 20000) return;
      if (!d.moved) stash(d.backup);
      d.moved = true;
      if (p[1] === null || e.altKey) p[1] = d.target.p[1];
      d.target.p.splice(0, 3, ...p);
    }
    draw();
  }
  function endDrag() {
    const moved = dragging?.moved;
    if (dragging?.ref) inspectReference(dragging.ref);
    dragging = null;
    if (moved) render();
  }
  function bindCanvas() {
    canvas.onpointerdown = begin;
    canvas.onpointermove = move;
    canvas.onpointerup = canvas.onpointercancel = canvas.onlostpointercapture = endDrag;
    canvas.oncontextmenu = e => {
      e.preventDefault();
      const t = hit(...position(e));
      if (t?.j !== undefined) edit(() => selectedWave().route.splice(t.j, 1));
      else mode('pick');
    };
    canvas.onwheel = e => { e.preventDefault(); zoomAt(...position(e), Math.exp(-e.deltaY * .0015)); };
    canvas.ondblclick = e => {
      if (tool !== 'pick' || hit(...position(e))) return;
      const [x, y] = position(e);
      zoomAt(x, y, 1.7);
    };
  }
  function draw() {
    if (!plan || !canvas?.clientWidth || !scene) return;
    const w = canvas.clientWidth, h = canvas.clientHeight, ratio = window.devicePixelRatio || 1;
    if (canvas.width !== Math.round(w * ratio) || canvas.height !== Math.round(h * ratio)) {
      canvas.width = Math.round(w * ratio);
      canvas.height = Math.round(h * ratio);
    }
    const c = canvas.getContext('2d');
    c.setTransform(ratio, 0, 0, ratio, 0, 0);
    c.clearRect(0, 0, w, h);
    if (terrain) {
      const t = scene.terrain, size = t.step * t.width * zoom;
      const [left, bottom] = screen([t.x, 0, t.z]);
      c.save();
      c.translate(left, bottom);
      c.scale(1, -1);
      c.drawImage(terrain, 0, 0, size, size);
      c.restore();
    }
    const grid = [1, 2, 5, 10, 20, 50, 100, 200, 500, 1000, 2000, 5000].find(n => n * zoom >= 42) || 5000;
    const [ox, oy] = screen([0, 0, 0]), step = grid * zoom;
    c.beginPath();
    for (let i = ox % step; i < w; i += step) { c.moveTo(i, 0); c.lineTo(i, h); }
    for (let i = oy % step; i < h; i += step) { c.moveTo(0, i); c.lineTo(w, i); }
    c.strokeStyle = '#a8ddeb20'; c.lineWidth = 1; c.stroke();
    function path(points, ink, faint) {
      c.beginPath();
      points.forEach((p, i) => {
        const [x, y] = screen(p);
        if (i) c.lineTo(x, y); else c.moveTo(x, y);
      });
      c.strokeStyle = ink;
      c.setLineDash(faint ? [3, 5] : []);
      c.lineWidth = faint ? 1 : 2;
      c.stroke(); c.setLineDash([]);
      if (!faint && points.length > 1) {
        for (let j = 1; j < points.length; j++) {
          const [u, v] = screen(points[j - 1]), [x, y] = screen(points[j]);
          if (Math.hypot(x - u, y - v) < 30) continue;
          c.save();
          c.translate((x + u) / 2, (y + v) / 2);
          c.rotate(Math.atan2(y - v, x - u));
          c.fillStyle = ink;
          c.beginPath(); c.moveTo(6, 0); c.lineTo(-4, 5); c.lineTo(-4, -5); c.closePath(); c.fill();
          c.restore();
        }
      }
    }
    function dot(p, radius, ink, outline = false) {
      const [x, y] = screen(p);
      c.beginPath(); c.arc(x, y, radius, 0, Math.PI * 2);
      if (outline) { c.lineWidth = 1.5; c.strokeStyle = ink; c.stroke(); }
      else { c.fillStyle = ink; c.fill(); }
    }
    if (refs) {
      for (const r of scene.routes) path(r, '#9fc5d86b', true);
      for (const p of scene.points) dot(p, 1.6, '#d2f5ff69');
      for (const r of scene.refs) {
        dot(r.pos, 4, color(r) + 'c0', true);
        if (r.route.length) path([r.pos, ...r.route], color(r) + '99', true);
      }
    }
    c.font = 'bold 11px "Segoe UI"'; c.textAlign = 'center'; c.textBaseline = 'middle';
    function pin(p, ink, text, on, square) {
      const [x, y] = screen(p);
      if (on) dot(p, 14, '#ffffff', true);
      c.save();
      c.translate(x, y); c.fillStyle = ink;
      if (square) c.fillRect(-9, -9, 18, 18);
      else { c.rotate(Math.PI / 4); c.fillRect(-8, -8, 16, 16); }
      c.restore();
      c.fillStyle = '#06131b'; c.fillText(text, x, y + .5);
    }
    plan.waves.forEach((a, i) => {
      const ink = color(a), active = time >= a.at, on = selected === i;
      c.globalAlpha = on || active ? 1 : .45;
      if (on || active) dot(a.pos, a.radius * zoom, ink + '70', true);
      path([a.pos, ...a.route], ink, !active);
      if (on) a.route.forEach((p, j) => {
        dot(p, 5, ink);
        const [x, y] = screen(p); c.fillStyle = '#fff'; c.fillText(j + 1, x, y - 12);
      });
      if (active) {
        for (let n = 0; n < a.repeat; n++) {
          const age = time - a.at - n * a.gap;
          if (age < 0) break;
          if (age < 2) dot(a.pos, 12 + age * 12, ink, true);
          let d = age * 10 * a.speed, prev = a.pos;
          for (const next of a.route) {
            const len = Math.hypot(...next.map((v, k) => v - prev[k]));
            if (d < len) { prev = next.map((v, k) => prev[k] + (v - prev[k]) * d / len); break; }
            d -= len;
            prev = next;
          }
          if (a.route.length) { dot(prev, 5, '#fff'); dot(prev, 3.5, ink); }
        }
      }
      pin(a.pos, ink, i + 1, on, a.side === 'npc');
      c.globalAlpha = 1;
    });
    pin(plan.player, blue, 'P', selected < 0, true);
    c.fillStyle = '#d3e8ec'; c.fillRect(16, h - 17, step, 2);
    c.fillText(grid + ' m', 16 + step / 2, h - 27);
    c.fillText('+Z ↑', w - 26, 20);
    clock.textContent = Math.floor(time) + ' s';
    timeline.value = Math.floor(time);
  }
  function animate(now) {
    if (!playing) return;
    time = Math.min(duration, time + Math.min(.25, (now - last) / 1000) * Number($('ws-rate').value));
    last = now;
    draw();
    if (time < duration) requestAnimationFrame(animate); else pause();
  }
  function pause() {
    playing = false;
    if (play) play.textContent = '▶';
  }
  function togglePlay() {
    if (playing) return pause();
    if (time >= duration) time = 0;
    playing = true;
    play.textContent = 'Ⅱ';
    last = performance.now();
    requestAnimationFrame(animate);
  }

  async function task(fn) {
    if (busy) return;
    busy = true;
    pause();
    maps.setAttribute('aria-busy', 'true');
    tell(note, T('处理中…', 'Working…'));
    try {
      const result = await fn();
      tell(note, result || '');
    } catch (e) { tell(note, e.message, true); }
    finally {
      busy = false;
      maps.removeAttribute('aria-busy');
      if (siteSelect && plan) siteSelect.value = plan.site;
    }
  }
  async function load(site, data) {
    if (!Object.hasOwnProperty.call(catalog.sites, site)) throw new Error(T('本机没有此场景', 'Site unavailable'));
    const next = await request('scene', {site});
    scene = next;
    prepareTerrain();
    plan = data || {v: 1, site, title: T('新任务', 'New mission') + ' · ' + site, waves: [], player: [...scene.player]};
    selected = -1; before = []; after = []; time = 0; tool = 'pick'; filter = ''; dirty = false;
    mapPage();
    return T('原版参考', 'Reference') + ' · ' + scene.refs.length + T(' 处刷新点或区域中心，', ' spawn points or areas, ') +
      scene.routes.length + T(' 段路线。仅应用自定义波次。', ' path segments. Only custom waves will be applied.');
  }
  function replace(fn) {
    if (dirty) confirmIn(maps, T('打开新任务会丢弃未保存修改，继续？', 'Discard unsaved changes and open a mission?'), fn);
    else fn();
  }
  function openData(data) {
    replace(() => task(() => load(data.site, data)));
  }
  function library() {
    pause();
    const list = box('ws-library-list'), msg = status(), shade = box('ws-shade');
    let ticket = 0;
    const done = () => shade.remove();
    const open = async (action, payload) => {
      try {
        const result = await request(action, payload);
        done();
        openData(result.plan);
      } catch (e) { tell(msg, e.message, true); }
    };
    async function fetchList(shared) {
      const my = ++ticket;
      list.replaceChildren();
      tell(msg, T('读取中…', 'Loading…'));
      try {
        const r = await request(shared ? 'shared' : 'list');
        if (my !== ticket) return;
        tell(msg, shared ? T('测试员共享快照，打开后只编辑本地副本。', 'Shared snapshots open as local copies.') :
          T('每次保存都保留一个版本。', 'Each save keeps a new version.'));
        if (!r.maps.length) list.append(el('p', T('还没有方案', 'No plans yet')));
        for (const item of r.maps) {
          list.append(btn(item.title + '  ·  ' + item.site + (shared ? '  ·  #' + item.id + '  ' + item.author : ''),
            () => open(shared ? 'download' : 'open', {id: item.id})));
        }
      } catch (e) { if (ticket === my) tell(msg, e.message, true); }
    }
    const text = el('textarea');
    text.rows = 3;
    text.placeholder = T('粘贴方案 JSON，或导出当前方案后复制给其他人', 'Paste plan JSON here, or export and copy your plan');
    const exportBtn = btn(T('导出文本', 'Export'), () => {
      text.value = JSON.stringify(plan);
      text.focus(); text.select();
      tell(msg, T('按 Ctrl+C 复制，其他人粘贴后点导入。', 'Press Ctrl+C to copy. Others can paste and import.'));
    });
    const loadBtn = btn(T('导入文本', 'Import'), () => open('import', {text: text.value}));
    const direct = input('', T('共享编号', 'Shared ID'), 'number');
    const get = btn(T('按编号打开', 'Open ID'), () => open('download', {id: Number(direct.value)}));
    const panel = box('ws-library', box('ws-row', btn(T('本地版本', 'Local'), () => fetchList(false)),
      btn(T('测试员共享', 'Shared'), () => fetchList(true)), direct, get, btn('×', done)), msg, list, text,
      box('ws-row', exportBtn, loadBtn));
    shade.append(panel);
    maps.append(shade);
    fetchList(false);
  }
  function savePlan() {
    return task(async () => {
      await request('save', {plan});
      dirty = false;
      return T('已保存到「方案库 → 本地版本」。', 'Saved to Library → Local.');
    });
  }
  function mapPage() {
    observer?.disconnect();
    pause();
    const name = input(plan.title, T('任务名称', 'Mission name'));
    name.id = 'ws-name'; name.maxLength = 60;
    name.oninput = () => { plan.title = name.value; dirty = true; };
    siteSelect = select(catalog.sites, plan.site, T('场景', 'Site'));
    siteSelect.onchange = () => {
      const site = siteSelect.value;
      siteSelect.value = plan.site;
      replace(() => task(() => load(site)));
    };
    const publish = () => confirmIn(maps, T('将当前方案分享给所有已登录的测试员？只上传任务布局和波次。', 'Share this layout and its waves with all testers?'), () =>
      task(async () => {
        const r = await request('publish', {plan});
        return T('已共享，编号 #', 'Shared as #') + r.id;
      }));
    const apply = () => confirmIn(maps, T('应用到「测试场」首关？将备份当前关卡。联机时所有人需应用相同方案。', 'Apply to the first Test Range mission? The current mission will be backed up. All peers need the same plan.'), () =>
      task(async () => {
        await request('apply', {plan});
        return T('已应用。进游戏选择「测试场」首关，暂停菜单可退出。', 'Applied. Play the first Test Range mission. Exit via pause.');
      }));
    const restore = () => confirmIn(maps, T('还原应用方案前的测试场？', 'Restore the original Test Range?'), () =>
      task(async () => { await request('restore'); return T('测试场已还原', 'Test Range restored.'); }));
    const top = box('ws-row ws-top', siteSelect, name, btn(T('新建', 'New'), () => replace(() => task(() => load(plan.site)))),
      btn(T('方案库', 'Library'), library), btn(T('保存', 'Save'), savePlan),
      btn(T('共享', 'Share'), publish), btn(T('还原', 'Restore'), restore), btn(T('应用到测试场', 'Apply to range'), apply, 'primary'));
    waves = box('ws-waves');
    summary = el('small');
    side = box('ws-inspect');
    plot = box('ws-plot');
    canvas = el('canvas');
    canvas.setAttribute('aria-label', T('地图，滚轮缩放，拖动空白平移', 'Map, wheel zoom, drag background to pan'));
    coord = el('small', '', 'ws-coord');
    plot.append(canvas, coord);
    const toolBtn = (text, name) => {
      const b = btn(text, () => mode(tool === name ? 'pick' : name));
      b.dataset.tool = name;
      return b;
    };
    const reference = input('', T('原版参考', 'Reference'), 'checkbox');
    reference.checked = refs;
    reference.onchange = () => { refs = reference.checked; draw(); };
    reference.title = T('空心标记和虚线路线来自原版任务。悬停查看单位，动态脚本不能全部解析。', 'Hollow markers and dashed routes are stock references. Hover for units. Dynamic scripts may be missing.');
    undo = btn('↶', () => history(before, after)); undo.title = 'Ctrl+Z';
    redo = btn('↷', () => history(after, before)); redo.title = 'Ctrl+Y';
    actions = box('ws-row ws-tools', toolBtn(T('选择', 'Pick'), 'pick'), toolBtn(T('◆ 怪物', '◆ Enemy'), 'enemy'),
      toolBtn('■ NPC', 'npc'), undo, redo, btn(T('任务区', 'Focus'), focusArea), btn(T('全图', 'Fit'), fit), caption(T('原版参考', 'Stock'), reference));
    timeline = input(time, T('时间轴', 'Time'), 'range');
    timeline.min = 0;
    timeline.oninput = () => { pause(); time = Number(timeline.value); draw(); };
    clock = el('output');
    play = btn('▶', togglePlay);
    play.title = T('播放示意，按 10 米/秒 × 行进倍率估算，不模拟 AI 寻路。', 'Preview at 10 m/s × speed. AI navigation is not simulated.');
    const rate = select({'1': '1×', '2': '2×', '5': '5×', '10': '10×'}, '2', T('播放速度', 'Rate'));
    rate.id = 'ws-rate';
    const playback = box('ws-row ws-play', play, timeline, clock, rate);
    note = status();
    const board = box('ws-board', box('ws-left', el('h3', T('刷新顺序', 'Spawns')), summary, waves),
      box('ws-center', actions, plot, playback, el('small', T('拖移 · 滚轮缩放 · 点击空心标记复制原版刷新 · 路线按 10 m/s × 倍率示意', 'Drag · Wheel zoom · Click hollow pins to copy · Preview at 10 m/s × speed'))), side);
    maps.replaceChildren(top, board, note);
    bindCanvas();
    render();
    focusArea();
    observer = new ResizeObserver(() => {
      if (zoom === .01 && canvas.clientWidth > 0) focusArea();
      else draw();
    });
    observer.observe(plot);
  }
  let active = '', game = '';
  function show(name) {
    active = name;
    maps.hidden = name !== 'maps';
    settings.hidden = name !== 'config';
    if (maps.hidden) pause();
    if (game !== info.game && (name === 'maps' || name === 'config')) {
      game = info.game;
      catalog = null;
      configState.clear();
      plan = null;
      scene = null;
      observer?.disconnect();
    }
    if (!maps.hidden && !busy) {
      if (plan) { if (zoom === .01) focusArea(); else draw(); return; }
      note = status();
      maps.replaceChildren(note, btn(T('重新载入', 'Reload'), () => show('maps')));
      task(async () => {
        catalog = await request('catalog');
        return load('M045');
      });
    } else if (!settings.hidden) configs();
  }
  document.addEventListener('keydown', e => {
    if (active !== 'maps' || !plan || busy || maps.querySelector('.ws-shade') || e.target.closest('input, select, textarea')) return;
    if (e.ctrlKey && e.key.toLowerCase() === 's') savePlan();
    else if (e.ctrlKey && e.key.toLowerCase() === 'z') history(before, after);
    else if (e.ctrlKey && e.key.toLowerCase() === 'y') history(after, before);
    else if (e.key === 'Delete') remove();
    else if (e.key === 'Escape') mode('pick');
    else return;
    e.preventDefault();
  });
  return {show, localize() {
    if (active === 'maps' && plan && !busy) mapPage();
    if (active === 'config') configs();
  }};
})();
