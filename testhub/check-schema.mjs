// Before a deploy (wrangler.toml [build]): the live D1 must already have every table, column, index and trigger of
// schema.sql, else the new Worker would answer 500 to whoever's query names a missing one. Read only.
// wrangler dev (WRANGLER_COMMAND=dev) works on the local database: not checked.
import { execFileSync } from 'node:child_process';
import { readFileSync } from 'node:fs';
import { DatabaseSync } from 'node:sqlite';
import { fileURLToPath } from 'node:url';

const QUERY = "SELECT m.type, m.name, c.name AS col FROM sqlite_master m LEFT JOIN pragma_table_info(m.name) c "
  + "ON m.type = 'table' WHERE m.name NOT LIKE 'sqlite_%' AND m.name NOT LIKE '_cf_%'";

const keys = (rows) => new Set(rows.map((r) => `${r.type} ${r.name}${r.col ? '.' + r.col : ''}`));

export function expected(schema) {
  const db = new DatabaseSync(':memory:');
  db.exec(schema);
  return keys(db.prepare(QUERY).all());
}

// What `rows` (QUERY on the live database) lacks of `schema`.
export function missing(schema, rows) {
  const live = keys(rows);
  return [...expected(schema)].filter((k) => !live.has(k)).sort();
}

function liveRows(dir) {
  // One command line (wrangler is a .cmd on Windows): QUERY has no double quote in it.
  const out = execFileSync(`npx --no-install wrangler d1 execute edf6-testhub --remote --json --config wrangler.toml --command "${QUERY}"`,
    { cwd: dir, encoding: 'utf8', shell: true, timeout: 60000, stdio: ['ignore', 'pipe', 'inherit'] });
  const answer = JSON.parse(out.slice(out.indexOf('[')));
  if (!answer[0]?.success || !answer[0].results.length) throw new Error('no answer from the live database');
  return answer[0].results;
}

if (process.argv[1] === fileURLToPath(import.meta.url) && process.env.WRANGLER_COMMAND !== 'dev') {
  const dir = fileURLToPath(new URL('.', import.meta.url));
  let lacks;
  try { lacks = missing(readFileSync(new URL('schema.sql', import.meta.url), 'utf8'), liveRows(dir)); } catch (e) {
    console.error('deploy refused: the live database could not be checked: ' + e.message);
    process.exit(1);
  }
  if (lacks.length) {
    console.error('deploy refused: run the migrations/ that add these to the live database first:\n  ' + lacks.join('\n  '));
    process.exit(1);
  }
  console.log('live database has everything schema.sql names');
}
