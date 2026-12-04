'use strict';
// Versions of an outline (/outline.html), as plain functions on the outline JSON (src/outline.js normalize()):
// - merge(origin, mine, theirs): someone saved while I was editing. Each world line, step, timeline period, row and
//   card is one item; an item only one side changed takes that side's change, an item both changed differently is a
//   conflict (mine kept, or theirs with prefer = 'theirs'). The order of lines, of each line's steps etc. is merged as a
//   list: my order, with the other side's additions put after their neighbour and its removals dropped.
// - diff(a, b): what changed from version a to version b, item by item, for the version history.
// Loaded by the page (window.OutlineVersions) and by the tests (node: module.exports).

(function (root) {
  const pick = (o, keys) => {
    const out = {};
    for (const k of keys) if (o[k] != null && o[k] !== '' && !(Array.isArray(o[k]) && !o[k].length)) out[k] = o[k];
    return out;
  };
  const LANE = ['name', 'note', 'tone', 'after'];
  const STEP = ['title', 'tag', 'body', 'tone'];
  const ERA = ['name'];
  const ROW = ['name', 'tone'];
  const CARD = ['title', 'tag', 'body', 'tone', 'era'];

  // The outline as items: key -> JSON text (`title`, `L:` lines, `S:` steps, `E:` periods, `R:` rows, `C:` cards) and
  // lists: key -> ids in order (`lanes`, `P:<line>` its steps, `eras`, `rows`, `Q:<row>` its cards).
  function flatten(o) {
    const items = new Map(), lists = new Map(), names = new Map();
    if (!o) return { items, lists, names };
    items.set('title', JSON.stringify(o.title || ''));
    lists.set('lanes', (o.lanes || []).map((l) => l.id));
    for (const l of o.lanes || []) {
      items.set('L:' + l.id, JSON.stringify(pick(l, LANE)));
      names.set('L:' + l.id, l.name);
      lists.set('P:' + l.id, l.steps.map((s) => s.id));
      for (const s of l.steps) { items.set('S:' + s.id, JSON.stringify(pick(s, STEP))); names.set('S:' + s.id, s.title); }
    }
    const tl = o.timeline || { eras: [], rows: [] };
    lists.set('eras', tl.eras.map((e) => e.id));
    for (const e of tl.eras) { items.set('E:' + e.id, JSON.stringify(pick(e, ERA))); names.set('E:' + e.id, e.name); }
    lists.set('rows', tl.rows.map((r) => r.id));
    for (const r of tl.rows) {
      items.set('R:' + r.id, JSON.stringify(pick(r, ROW)));
      names.set('R:' + r.id, r.name);
      lists.set('Q:' + r.id, r.cards.map((c) => c.id));
      for (const c of r.cards) { items.set('C:' + c.id, JSON.stringify(pick(c, CARD))); names.set('C:' + c.id, c.title); }
    }
    return { items, lists, names };
  }

  // A list both sides may have changed: `keep`'s order, without what `other` removed (since `base`), with what `other`
  // added put right after the item it follows in `other` (or first).
  function mergeList(base = [], keep = [], other = []) {
    const b = new Set(base), o = new Set(other);
    const out = keep.filter((id) => !(b.has(id) && !o.has(id)));
    other.forEach((id, i) => {
      if (b.has(id) || out.includes(id)) return;
      const prev = other.slice(0, i).reverse().find((x) => out.includes(x));
      out.splice(prev ? out.indexOf(prev) + 1 : 0, 0, id);
    });
    return out;
  }

  const same = (a, b) => JSON.stringify(a) === JSON.stringify(b);

  function merge(origin, mine, theirs, prefer = 'mine') {
    const B = flatten(origin), M = flatten(mine), T = flatten(theirs);
    const items = new Map(), conflicts = [];
    let taken = 0;
    for (const k of new Set([...B.items.keys(), ...M.items.keys(), ...T.items.keys()])) {
      const b = B.items.get(k), m = M.items.get(k), t = T.items.get(k);
      let v;
      if (m === t) v = m;
      else if (m === b) { v = t; taken++; }
      else if (t === b) v = m;
      else {
        v = prefer === 'theirs' ? t : m;
        conflicts.push({ key: k, kind: k[0], name: M.names.get(k) ?? T.names.get(k) ?? B.names.get(k) ?? '', mine: m === undefined ? 'gone' : 'changed', theirs: t === undefined ? 'gone' : 'changed' });
      }
      if (v !== undefined) items.set(k, JSON.parse(v));
    }
    const list = (k) => {
      const b = B.lists.get(k), m = M.lists.get(k), t = T.lists.get(k);
      if (same(m, t)) return m || [];
      if (same(m, b)) { taken++; return t || []; }
      if (same(t, b)) return m || [];
      return prefer === 'theirs' ? mergeList(b, t, m) : mergeList(b, m, t);
    };
    const out = { title: items.get('title') || '', lanes: [] };
    // Lines and their steps. A step still there but in no line (its line deleted on one side, or moved oddly) goes
    // back to the line it was in on my side or theirs, which comes back too if it was deleted.
    const laneIds = list('lanes');
    const placed = new Set();
    const laneObj = (id, src) => ({ id, ...(items.get('L:' + id) || JSON.parse(src.items.get('L:' + id) || 'null') || { name: '（未命名）' }), steps: [] });
    const lanes = new Map();
    for (const id of laneIds) if (items.has('L:' + id)) lanes.set(id, laneObj(id, M));
    for (const [id, l] of lanes) {
      for (const sid of list('P:' + id)) {
        if (placed.has(sid) || !items.has('S:' + sid)) continue;
        placed.add(sid);
        l.steps.push({ id: sid, tag: '', body: '', ...items.get('S:' + sid) });
      }
    }
    for (const k of items.keys()) {
      if (!k.startsWith('S:') || placed.has(k.slice(2))) continue;
      const sid = k.slice(2);
      const home = [M, T, B].map((x) => [...x.lists].find(([lk, ids]) => lk.startsWith('P:') && ids.includes(sid))).find(Boolean);
      if (!home) continue;
      const lid = home[0].slice(2);
      if (!lanes.has(lid)) lanes.set(lid, laneObj(lid, M.items.has('L:' + lid) ? M : T.items.has('L:' + lid) ? T : B));
      lanes.get(lid).steps.push({ id: sid, tag: '', body: '', ...items.get(k) });
      placed.add(sid);
    }
    for (const l of lanes.values()) {
      l.after = (l.after || []).filter((a) => lanes.has(a) && a !== l.id);
      l.note ||= '';
      l.tone ||= 'edf';
      out.lanes.push(l);
    }
    // The timeline, the same way.
    const eras = list('eras').filter((id) => items.has('E:' + id)).map((id) => ({ id, ...items.get('E:' + id) }));
    const eraIds = new Set(eras.map((e) => e.id));
    const rows = new Map(), cardsPlaced = new Set();
    const rowObj = (id, src) => ({ id, ...(items.get('R:' + id) || JSON.parse(src.items.get('R:' + id) || 'null') || { name: '（未命名）' }), cards: [] });
    for (const id of list('rows')) if (items.has('R:' + id)) rows.set(id, rowObj(id, M));
    const card = (cid) => {
      const c = { id: cid, tag: '', body: '', ...items.get('C:' + cid) };
      if (c.era && !eraIds.has(c.era)) delete c.era;
      return c;
    };
    for (const [id, r] of rows) {
      for (const cid of list('Q:' + id)) {
        if (cardsPlaced.has(cid) || !items.has('C:' + cid)) continue;
        cardsPlaced.add(cid);
        r.cards.push(card(cid));
      }
    }
    for (const k of items.keys()) {
      if (!k.startsWith('C:') || cardsPlaced.has(k.slice(2))) continue;
      const cid = k.slice(2);
      const home = [M, T, B].map((x) => [...x.lists].find(([lk, ids]) => lk.startsWith('Q:') && ids.includes(cid))).find(Boolean);
      if (!home) continue;
      const rid = home[0].slice(2);
      if (!rows.has(rid)) rows.set(rid, rowObj(rid, M.items.has('R:' + rid) ? M : T.items.has('R:' + rid) ? T : B));
      rows.get(rid).cards.push(card(cid));
      cardsPlaced.add(cid);
    }
    for (const r of rows.values()) r.tone ||= 'edf';
    if (eras.length || rows.size) out.timeline = { eras, rows: [...rows.values()] };
    return { merged: out, conflicts, taken };
  }

  const KIND = { L: '世界线', S: '步骤', E: '时间段', R: '时间线行', C: '时间线卡片' };
  const FIELD = { title: '标题', name: '名称', note: '说明', tag: '标签', body: '内容', tone: '颜色', after: '接在哪些线后面', era: '时间段' };

  // What changed from a to b: [{kind: 'add' | 'remove' | 'change' | 'move', what: '步骤', name, fields: [{field, from, to}]}].
  function diff(a, b) {
    const A = flatten(a), Bf = flatten(b);
    const out = [];
    if (A.items.get('title') !== Bf.items.get('title')) {
      out.push({ kind: 'change', what: '大纲', name: b?.title || '', fields: [{ field: '标题', from: a?.title || '', to: b?.title || '' }] });
    }
    const keys = [...new Set([...A.items.keys(), ...Bf.items.keys()])].filter((k) => k !== 'title');
    const where = (F, id, prefix) => [...F.lists].find(([lk, ids]) => lk.startsWith(prefix) && ids.includes(id));
    for (const k of keys) {
      const what = KIND[k[0]];
      const x = A.items.get(k), y = Bf.items.get(k);
      const name = Bf.names.get(k) ?? A.names.get(k) ?? '';
      if (x === undefined) { out.push({ kind: 'add', what, name, fields: [] }); continue; }
      if (y === undefined) { out.push({ kind: 'remove', what, name, fields: [] }); continue; }
      if (x !== y) {
        const p = JSON.parse(x), q = JSON.parse(y);
        const fields = [...new Set([...Object.keys(p), ...Object.keys(q)])].filter((f) => !same(p[f], q[f]))
          .map((f) => ({ field: FIELD[f] || f, from: Array.isArray(p[f]) ? p[f].map((id) => A.names.get('L:' + id) || id).join('、') : p[f] ?? '',
            to: Array.isArray(q[f]) ? q[f].map((id) => Bf.names.get('L:' + id) || id).join('、') : q[f] ?? '' }));
        out.push({ kind: 'change', what, name, fields });
      }
      // A step or card now in another line / row.
      if (k[0] === 'S' || k[0] === 'C') {
        const prefix = k[0] === 'S' ? 'P:' : 'Q:', parent = k[0] === 'S' ? 'L:' : 'R:';
        const id = k.slice(2), from = where(A, id, prefix), to = where(Bf, id, prefix);
        if (from && to && from[0] !== to[0]) {
          out.push({ kind: 'move', what, name, fields: [{ field: k[0] === 'S' ? '世界线' : '行', from: A.names.get(parent + from[0].slice(2)) || '', to: Bf.names.get(parent + to[0].slice(2)) || '' }] });
        }
      }
    }
    const order = (k, what) => {
      const x = (A.lists.get(k) || []).filter((id) => (Bf.lists.get(k) || []).includes(id));
      const y = (Bf.lists.get(k) || []).filter((id) => x.includes(id));
      if (!same(x, y)) out.push({ kind: 'move', what, name: '', fields: [] });
    };
    order('lanes', '世界线的顺序');
    for (const lk of Bf.lists.keys()) if (lk.startsWith('P:') && A.lists.has(lk)) order(lk, `「${Bf.names.get('L:' + lk.slice(2))}」里步骤的顺序`);
    order('eras', '时间段的顺序');
    order('rows', '时间线行的顺序');
    return out;
  }

  const api = { merge, diff, mergeList, flatten };
  if (typeof module === 'object' && module.exports) module.exports = api;
  else root.OutlineVersions = api;
})(typeof window === 'object' ? window : globalThis);
