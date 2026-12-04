-- 2026-12-04: outline version history (src/outline.js): every save is kept in outline_revisions. schema.sql has the
-- table for a new database; run this once on a database made before. The outlines as they are now become their
-- current version's entry (a second run adds nothing).
CREATE TABLE IF NOT EXISTS outline_revisions (
  grp TEXT NOT NULL,
  book INTEGER NOT NULL,
  version INTEGER NOT NULL,
  data TEXT NOT NULL,
  saved_by TEXT,
  saved_at INTEGER NOT NULL,
  note TEXT NOT NULL DEFAULT '',
  PRIMARY KEY (grp, book, version)
);
INSERT INTO outline_revisions (grp, book, version, data, saved_by, saved_at, note)
  SELECT grp, book, version, data, updated_by, COALESCE(updated_at, 0), '' FROM story_outlines WHERE true
  ON CONFLICT(grp, book, version) DO NOTHING;
