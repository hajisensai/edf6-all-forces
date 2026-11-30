-- 2026-11-30: players' feedback comes from the installer exe only (POST /api/exe-feedback, src/worker.js): each such
-- report keeps the exe's machine id (a salted SHA-256 of Windows' MachineGuid) and a one-line system summary. The
-- download page's form (author '@download', 2026-11-29) is gone: its reports become the exe's author '@player', still
-- for developers only, and its rate-limit rows go. schema.sql already has the columns for a new database; run this once
-- on a database made before (ALTER TABLE has no IF NOT EXISTS: a second run fails with "duplicate column", nothing changes).
ALTER TABLE reports ADD COLUMN machine_id TEXT NOT NULL DEFAULT '';
ALTER TABLE reports ADD COLUMN client TEXT NOT NULL DEFAULT '';
UPDATE reports SET author = '@player' WHERE author = '@download';
DELETE FROM write_log WHERE author >= 'download-feedback:' AND author < 'download-feedback;';
