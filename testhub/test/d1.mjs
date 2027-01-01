// A D1 stand-in over node:sqlite for the tests: prepare(sql).bind(...).first()/all()/run(), batch() in one
// transaction, the real schema.sql loaded.
import { DatabaseSync } from 'node:sqlite';
import { readFileSync } from 'node:fs';

// D1 的 meta.changes 把触发器写的行也算进去（decisions 每写一行再加一次 revision），node:sqlite 的 run().changes 不算。
function changesOf(db, run) {
  const total = () => Number(db.prepare('SELECT total_changes() AS n').get().n);
  const before = total();
  run();
  return total() - before;
}

export function d1() {
  const db = new DatabaseSync(':memory:');
  db.exec(readFileSync(new URL('../schema.sql', import.meta.url), 'utf8'));
  const plain = (row) => (row ? { ...row } : null);
  const stmt = (sql, args = []) => ({
    bind: (...a) => stmt(sql, a),
    first: async () => plain(db.prepare(sql).get(...args)),
    all: async () => ({ results: db.prepare(sql).all(...args).map(plain) }),
    run: async () => ({ meta: { changes: changesOf(db, () => db.prepare(sql).run(...args)) } }),
    exec: () => {
      let results;
      const changes = changesOf(db, () => { results = db.prepare(sql).all(...args).map(plain); });
      return { results, meta: { changes } };
    },
  });
  return {
    raw: db,
    prepare: (sql) => stmt(sql),
    batch: async (list) => {
      db.exec('BEGIN');
      let out;
      try { out = list.map((s) => s.exec()); db.exec('COMMIT'); } catch (e) { db.exec('ROLLBACK'); throw e; }
      return out;
    },
  };
}
