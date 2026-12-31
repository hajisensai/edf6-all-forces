-- Run once before updating the Worker. Legacy reports have no role field.
-- Identify monthly records by the uploader's title and format. Early clients
-- could also append an archive to a pre-existing row with the same title.
ALTER TABLE reports ADD COLUMN dev_only INTEGER NOT NULL DEFAULT 0 CHECK (dev_only IN (0, 1));
WITH legacy AS (
  SELECT id, result, source, case_id, note,
    rtrim(substr(note, 1, instr(note || char(10), char(10)) - 1), char(13)) AS heading
  FROM reports
  WHERE machine_id = '' AND author <> '@player'
    AND instr(note, '[d3d-calls] D3D11 调用记录 ') = 1
)
UPDATE reports SET dev_only = 1 WHERE id IN (
  SELECT id FROM legacy
  WHERE heading = '[d3d-calls] D3D11 调用记录 ' || strftime('%Y-%m', substr(heading, -7) || '-01')
    AND (
      (result = 'info' AND source = 'web' AND case_id IS NULL AND
        (note = heading OR instr(replace(note, char(13), ''), heading || char(10) || '每个附件是一局自动测试的调用记录。') = 1))
      OR EXISTS (SELECT 1 FROM files WHERE report_id = legacy.id
        AND (name GLOB 'd3d-calls-????????????????.zip' OR name GLOB 'd3d-calls-????????????????-????????????.zip'))
    )
);
