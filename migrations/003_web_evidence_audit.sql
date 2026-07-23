ALTER TABLE web_evidence
  ADD COLUMN source_family VARCHAR(255) NOT NULL DEFAULT '' AFTER domain_name,
  ADD COLUMN matched_character VARCHAR(512) NOT NULL DEFAULT '' AFTER snippet,
  ADD COLUMN matched_work VARCHAR(512) NOT NULL DEFAULT '' AFTER matched_character,
  ADD COLUMN extracted_year SMALLINT NULL AFTER matched_work,
  ADD COLUMN evidence_grade VARCHAR(32) NOT NULL DEFAULT 'none' AFTER extracted_year,
  ADD COLUMN decision_reason VARCHAR(1024) NOT NULL DEFAULT '' AFTER evidence_grade;

CREATE INDEX ix_evidence_family ON web_evidence(source_family);
