-- Decision board, its notes, and report timelines (/dev) without touching existing data. Repeatable.
CREATE TABLE IF NOT EXISTS decisions (
  id TEXT PRIMARY KEY,                -- [A-Za-z0-9_-]{1,40}, chosen by the writer (pr437-ab12cd, r123, ...)
  kind TEXT NOT NULL,                 -- pr / leftover / feedback / issue / review / design / other
  title TEXT NOT NULL,
  ask TEXT NOT NULL DEFAULT '',       -- what is being asked, in plain words
  pros TEXT NOT NULL DEFAULT '',
  cons TEXT NOT NULL DEFAULT '',
  choices TEXT NOT NULL DEFAULT '[]', -- JSON [{key,label}] when the answer is one of several options
  source TEXT NOT NULL DEFAULT '',    -- where it came from (PR #N, report #N, a doc)
  original TEXT NOT NULL DEFAULT '',  -- the user's own words it rests on
  rec TEXT NOT NULL DEFAULT '',       -- the writer's recommendation: do / skip / never / later / weigh
  state TEXT NOT NULL DEFAULT 'open', -- open / done / dropped (withdrawn)
  resolution TEXT NOT NULL DEFAULT '',-- closing note (what was done, which PR); dropped ones say so
  verdict TEXT NOT NULL DEFAULT '',   -- do / choice / skip / later / never / explain / mockup / delegate
  choice TEXT NOT NULL DEFAULT '',    -- verdict choice: the picked key
  verdict_by TEXT NOT NULL DEFAULT '',
  verdict_at INTEGER,
  files TEXT NOT NULL DEFAULT '[]',
  created_at INTEGER NOT NULL,
  updated_at INTEGER NOT NULL
);
CREATE INDEX IF NOT EXISTS decisions_created ON decisions(created_at);
CREATE TABLE IF NOT EXISTS decision_notes (
  id INTEGER PRIMARY KEY AUTOINCREMENT,
  decision_id TEXT NOT NULL,
  author TEXT NOT NULL,               -- dev / claude
  account TEXT NOT NULL DEFAULT '',   -- the signed-in account that wrote it
  body TEXT NOT NULL,
  created_at INTEGER NOT NULL
);
CREATE INDEX IF NOT EXISTS decision_notes_d ON decision_notes(decision_id, created_at);

-- A report's timeline on the developer console (/dev): replies, status changes, private developer notes and the
-- reporter withdrawing it. reports.reply still holds the latest reply for the reporter's own view and the bot.
CREATE TABLE IF NOT EXISTS report_messages (
  id INTEGER PRIMARY KEY AUTOINCREMENT,
  report_id INTEGER NOT NULL,
  kind TEXT NOT NULL,                 -- reply / status / note (developers only) / withdraw
  author TEXT NOT NULL,
  body TEXT NOT NULL DEFAULT '',
  status TEXT NOT NULL DEFAULT '',    -- status: the new status
  at INTEGER NOT NULL
);
CREATE INDEX IF NOT EXISTS report_messages_r ON report_messages(report_id, id);
-- Earlier replies become the first timeline entry of their report (only where the report has none yet).
INSERT INTO report_messages (report_id, kind, author, body, status, at)
  SELECT r.id, 'reply', 'dev', r.reply, '', COALESCE(r.reply_at, r.at) FROM reports r
  WHERE r.reply != '' AND NOT EXISTS (SELECT 1 FROM report_messages m WHERE m.report_id = r.id);
