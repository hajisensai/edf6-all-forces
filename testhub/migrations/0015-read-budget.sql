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
