-- EDF 全军出击 测试站 (testhub/): builds mirrored into R2, test cases, testers' reports and the files they attach.
CREATE TABLE IF NOT EXISTS builds (
  id INTEGER PRIMARY KEY AUTOINCREMENT,
  name TEXT NOT NULL UNIQUE,          -- the zip's file name, also its R2 key under builds/
  version TEXT NOT NULL,
  channel TEXT NOT NULL,              -- nightly (main) / test (a branch build sent for one fix)
  commit_sha TEXT NOT NULL DEFAULT '',
  notes TEXT NOT NULL DEFAULT '',
  size INTEGER NOT NULL,
  sha256 TEXT NOT NULL,
  at INTEGER NOT NULL
);
CREATE TABLE IF NOT EXISTS cases (
  id INTEGER PRIMARY KEY AUTOINCREMENT,
  title TEXT NOT NULL,
  steps TEXT NOT NULL DEFAULT '',
  status TEXT NOT NULL DEFAULT 'todo', -- todo / verify / pass / fail / done / closed
  dev_note TEXT NOT NULL DEFAULT '',
  sort INTEGER NOT NULL DEFAULT 0,
  updated_at INTEGER NOT NULL
);
CREATE TABLE IF NOT EXISTS reports (
  id INTEGER PRIMARY KEY AUTOINCREMENT,
  case_id INTEGER,                    -- null: a problem of its own
  author TEXT NOT NULL,
  result TEXT NOT NULL,               -- pass / fail / new / info
  note TEXT NOT NULL DEFAULT '',
  version TEXT NOT NULL DEFAULT '',
  source TEXT NOT NULL DEFAULT 'web', -- web / exe
  at INTEGER NOT NULL,
  reply TEXT NOT NULL DEFAULT '',
  reply_at INTEGER,
  status TEXT NOT NULL DEFAULT 'open', -- the developer's handling: open / doing / verify / done / closed (migrations/0001)
  status_at INTEGER,
  dev_only INTEGER NOT NULL DEFAULT 0 CHECK (dev_only IN (0, 1)),
  machine_id TEXT NOT NULL DEFAULT '', -- a player's feedback from the installer exe (author @player): its salted machine id (migrations/0012)
  client TEXT NOT NULL DEFAULT ''      -- and its one-line system summary (Windows, EDF.dll, plugin)
);
CREATE TABLE IF NOT EXISTS files (
  id INTEGER PRIMARY KEY AUTOINCREMENT,
  report_id INTEGER NOT NULL,
  name TEXT NOT NULL,
  size INTEGER NOT NULL,
  r2_key TEXT NOT NULL
);
CREATE INDEX IF NOT EXISTS files_report ON files(report_id);

-- Level plan (src/plan.js): proposals for new missions and for changing stock ones, their replies, and each group's
-- outline (the stock missions in order, new missions placed between them, loop markers). Rows belong to the
-- author's group (ACCOUNTS); only that group and developers see them. Text is stored cleaned (no control or
-- direction characters) and always shown as text, never as markup.
CREATE TABLE IF NOT EXISTS proposals (
  id INTEGER PRIMARY KEY AUTOINCREMENT,
  grp TEXT NOT NULL,
  kind TEXT NOT NULL,                 -- new / edit
  mission TEXT,                       -- edit: the stock mission's key (src/missions.json); new: null
  title TEXT NOT NULL,
  body TEXT NOT NULL DEFAULT '',
  author TEXT NOT NULL,
  status TEXT NOT NULL DEFAULT 'open', -- open / accepted / done / rejected (developers set it)
  created_at INTEGER NOT NULL,
  updated_at INTEGER NOT NULL
);
CREATE INDEX IF NOT EXISTS proposals_grp ON proposals(grp, id);
CREATE TABLE IF NOT EXISTS proposal_replies (
  id INTEGER PRIMARY KEY AUTOINCREMENT,
  proposal_id INTEGER NOT NULL,
  author TEXT NOT NULL,
  body TEXT NOT NULL,
  at INTEGER NOT NULL
);
CREATE INDEX IF NOT EXISTS proposal_replies_p ON proposal_replies(proposal_id, id);
CREATE TABLE IF NOT EXISTS outline (
  id INTEGER PRIMARY KEY AUTOINCREMENT,
  grp TEXT NOT NULL,
  kind TEXT NOT NULL,                 -- stock / new / loop
  mission TEXT,                       -- stock: its key
  proposal_id INTEGER,                -- new: the proposal it places
  note TEXT NOT NULL DEFAULT '',      -- loop: its label
  sort REAL NOT NULL,                 -- order within the group; an insert takes the midpoint of its neighbours
  author TEXT NOT NULL DEFAULT '',
  at INTEGER NOT NULL
);
CREATE INDEX IF NOT EXISTS outline_grp ON outline(grp, sort);
CREATE UNIQUE INDEX IF NOT EXISTS outline_stock ON outline(grp, mission) WHERE kind = 'stock';
CREATE UNIQUE INDEX IF NOT EXISTS outline_new ON outline(grp, proposal_id) WHERE kind = 'new';
-- One row per write to the plan, for the per-account rate limit; rows older than two days are dropped.
CREATE TABLE IF NOT EXISTS write_log (
  author TEXT NOT NULL,
  at INTEGER NOT NULL
);
CREATE INDEX IF NOT EXISTS write_log_a ON write_log(author, at);

-- Readable digests of the stock mission scripts (tools/make_mission_digest.py), uploaded by a developer
-- (tools/testhub.py digests) and readable by every logged-in account. Made from the game's own files: they live
-- only here, never in the repository.
CREATE TABLE IF NOT EXISTS mission_digests (
  mission TEXT PRIMARY KEY,           -- src/missions.json key
  body TEXT NOT NULL,
  at INTEGER NOT NULL
);

-- Each group's custom MOD story. Separate from the stock-mission planning outline.
CREATE TABLE IF NOT EXISTS story_missions (
  id INTEGER PRIMARY KEY AUTOINCREMENT,
  grp TEXT NOT NULL,
  title TEXT NOT NULL,
  body TEXT NOT NULL DEFAULT '',
  mission TEXT,
  status TEXT NOT NULL DEFAULT 'planned',
  sort REAL NOT NULL,
  author TEXT NOT NULL,
  created_at INTEGER NOT NULL,
  updated_at INTEGER NOT NULL,
  -- migrations/0008: what the mission is, the outline step it plays out, and the version edits are checked against
  goal TEXT NOT NULL DEFAULT '',
  enemies TEXT NOT NULL DEFAULT '',
  handoff TEXT NOT NULL DEFAULT '',
  book INTEGER,
  step TEXT,
  version INTEGER NOT NULL DEFAULT 1,
  updated_by TEXT
);
CREATE INDEX IF NOT EXISTS story_missions_grp ON story_missions(grp, sort, id);
-- Each group's story outlines (/outline.html, src/outline.js), numbered from 1 within the group; migrations/0005.
-- story_outline is the old one-per-group table, kept empty so the migrations stay runnable on a new database.
CREATE TABLE IF NOT EXISTS story_outline (
  grp TEXT PRIMARY KEY,
  data TEXT NOT NULL,
  version INTEGER NOT NULL,
  updated_by TEXT,
  updated_at INTEGER
);
CREATE TABLE IF NOT EXISTS story_outlines (
  grp TEXT NOT NULL,
  book INTEGER NOT NULL,            -- the outline's number within its group, from 1
  data TEXT NOT NULL,               -- the outline as JSON (src/outline.js normalize())
  version INTEGER NOT NULL,         -- bumped on every save; a save names the version it was edited from
  updated_by TEXT,
  updated_at INTEGER,
  author TEXT,                      -- who started it (migrations/0006)
  open INTEGER NOT NULL DEFAULT 0,  -- 1 = any account may edit it, not only its group (migrations/0009)
  main INTEGER NOT NULL DEFAULT 0,  -- 1 = the main outline: listed first, opened by default; at most one (migrations/0009)
  PRIMARY KEY (grp, book)
);
-- Every saved version of an outline (the newest src/outline.js REVISIONS of each), for its version history; migrations/0013.
CREATE TABLE IF NOT EXISTS outline_revisions (
  grp TEXT NOT NULL,
  book INTEGER NOT NULL,
  version INTEGER NOT NULL,
  data TEXT NOT NULL,               -- the outline as saved in that version
  saved_by TEXT,
  saved_at INTEGER NOT NULL,
  note TEXT NOT NULL DEFAULT '',    -- what the save changed, as its author put it (may be empty)
  PRIMARY KEY (grp, book, version)
);

-- Scores and reviews on the story outline's lines and steps, one per account and item (migrations/0004).
CREATE TABLE IF NOT EXISTS outline_ratings (
  grp TEXT NOT NULL,
  item TEXT NOT NULL,               -- "<outline number>/<lane or step id>" in that group (migrations/0005)
  author TEXT NOT NULL,
  score INTEGER NOT NULL CHECK (score BETWEEN 1 AND 5),
  body TEXT NOT NULL DEFAULT '',
  at INTEGER NOT NULL,
  PRIMARY KEY (grp, item, author)
);

-- External review (/rate.html, src/review.js, migrations/0007): published snapshots of outlines with their translations,
-- and the visitors' scores and comments on them.
CREATE TABLE IF NOT EXISTS review_items (
  id INTEGER PRIMARY KEY AUTOINCREMENT,
  grp TEXT NOT NULL,
  book INTEGER NOT NULL,
  version INTEGER NOT NULL,         -- the outline's version the snapshot (and its translations) were taken from
  data TEXT NOT NULL,               -- {"zh": outline, "en": outline, "ja": outline}
  active INTEGER NOT NULL DEFAULT 1,  -- shown on /rate.html now
  published_at INTEGER NOT NULL,
  UNIQUE (grp, book, version)
);
CREATE TABLE IF NOT EXISTS review_scores (
  item INTEGER NOT NULL,            -- review_items.id
  rater TEXT NOT NULL,              -- SHA-256 of the random token the reviewer's browser keeps
  score INTEGER CHECK (score IS NULL OR score BETWEEN 1 AND 5),   -- null = a comment without a score
  name TEXT NOT NULL DEFAULT '',
  body TEXT NOT NULL DEFAULT '',
  lang TEXT NOT NULL,               -- the language the reviewer read it in
  at INTEGER NOT NULL,
  PRIMARY KEY (item, rater)
);
-- One row per visitor write to the review, for the per-IP rate limit (a keyed hash, not the address); rows older than two days are dropped.
CREATE TABLE IF NOT EXISTS review_log (
  who TEXT NOT NULL,
  at INTEGER NOT NULL
);
CREATE INDEX IF NOT EXISTS review_log_who ON review_log (who, at);

-- The design list (/design.html): characters, vehicles, weapons… a group's story needs (migrations/0010).
CREATE TABLE IF NOT EXISTS story_designs (
  id INTEGER PRIMARY KEY AUTOINCREMENT,
  grp TEXT NOT NULL,
  kind TEXT NOT NULL,               -- src/design.js KINDS: character / vehicle / weapon / gear / map / monster / other
  name TEXT NOT NULL,
  status TEXT NOT NULL,             -- todo / drafting / making / done
  side TEXT NOT NULL DEFAULT '',    -- whose it is (EDF, 以太联军, 星导者……)
  look TEXT NOT NULL DEFAULT '',    -- how it looks
  body TEXT NOT NULL DEFAULT '',    -- what it is and does
  refs TEXT NOT NULL DEFAULT '',    -- references: stock look-alikes, model sources
  book INTEGER,                     -- the outline (of the same group) its steps are in
  steps TEXT NOT NULL DEFAULT '[]', -- JSON: outline step ids it appears in
  missions TEXT NOT NULL DEFAULT '[]', -- JSON: story_missions ids that use it
  author TEXT,
  updated_by TEXT,
  created_at INTEGER NOT NULL,
  updated_at INTEGER NOT NULL,
  version INTEGER NOT NULL DEFAULT 1
);
CREATE INDEX IF NOT EXISTS story_designs_grp ON story_designs (grp, id);

-- Decision board (src/decisions.js, /decisions): the questions an agent cannot settle alone (trade-offs, PR leftovers,
-- feedback to triage) and the developer's verdict on each. Agents write them with tools/testhub.py decisions; the
-- developer rules on the web page. A verdict carries an optimistic lock (the value it replaces). Attachments sit in
-- R2 under decisions/<id>/ and are listed in files as JSON [{name,type,key,bytes,by?}].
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

CREATE TABLE IF NOT EXISTS mission_maps (
  id INTEGER PRIMARY KEY AUTOINCREMENT,
  author TEXT NOT NULL,
  site TEXT NOT NULL,
  title TEXT NOT NULL,
  plan TEXT NOT NULL,
  at INTEGER NOT NULL
);

-- Nicknames and avatars (src/profile.js): what the pages show for an account; the other tables keep its login name.
CREATE TABLE IF NOT EXISTS profiles (
  user TEXT PRIMARY KEY,              -- the account's login name
  name TEXT NOT NULL DEFAULT '',      -- '': the login name is shown
  name_key TEXT UNIQUE,               -- the name without width, case and spaces: no two accounts look the same
  avatar TEXT NOT NULL DEFAULT '',    -- R2 avatars/<avatar>; '': none
  updated_at INTEGER NOT NULL
);

-- A revision read costs one row even when the board has hundreds of items.
CREATE TABLE IF NOT EXISTS decision_revision (
  id INTEGER PRIMARY KEY CHECK (id = 1),
  revision INTEGER NOT NULL
);
INSERT OR IGNORE INTO decision_revision (id, revision) VALUES (1, 0);
CREATE TRIGGER IF NOT EXISTS decisions_revision_insert AFTER INSERT ON decisions
BEGIN
  UPDATE decision_revision SET revision = revision + 1 WHERE id = 1;
END;
CREATE TRIGGER IF NOT EXISTS decisions_revision_update AFTER UPDATE ON decisions
BEGIN
  UPDATE decision_revision SET revision = revision + 1 WHERE id = 1;
END;
CREATE TRIGGER IF NOT EXISTS decisions_revision_delete AFTER DELETE ON decisions
BEGIN
  UPDATE decision_revision SET revision = revision + 1 WHERE id = 1;
END;
CREATE TRIGGER IF NOT EXISTS decision_notes_revision_insert AFTER INSERT ON decision_notes
BEGIN
  UPDATE decision_revision SET revision = revision + 1 WHERE id = 1;
END;
CREATE TRIGGER IF NOT EXISTS decision_notes_revision_update AFTER UPDATE ON decision_notes
BEGIN
  UPDATE decision_revision SET revision = revision + 1 WHERE id = 1;
END;
CREATE TRIGGER IF NOT EXISTS decision_notes_revision_delete AFTER DELETE ON decision_notes
BEGIN
  UPDATE decision_revision SET revision = revision + 1 WHERE id = 1;
END;
CREATE INDEX IF NOT EXISTS builds_latest ON builds(at DESC, id DESC);
CREATE INDEX IF NOT EXISTS builds_channel_latest ON builds(channel, at DESC, id DESC);
