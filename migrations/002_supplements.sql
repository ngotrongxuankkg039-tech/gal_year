CREATE TABLE IF NOT EXISTS supplemental_entries (
  id BIGINT AUTO_INCREMENT PRIMARY KEY,
  normalized_raw VARCHAR(512) NOT NULL,
  source VARCHAR(32) NOT NULL,
  character_external_id VARCHAR(64) NOT NULL,
  character_name VARCHAR(512) NOT NULL,
  work_external_id VARCHAR(64) NOT NULL,
  work_title VARCHAR(512) NOT NULL,
  earliest_year SMALLINT NOT NULL,
  score DECIMAL(6,5) NOT NULL,
  evidence_url VARCHAR(2048) NOT NULL,
  reason VARCHAR(1024) NOT NULL,
  created_at TIMESTAMP NOT NULL DEFAULT CURRENT_TIMESTAMP,
  UNIQUE KEY uq_supplement (normalized_raw(191), source, character_external_id, work_external_id),
  INDEX ix_supplement_raw (normalized_raw(191))
) CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_ai_ci;
