CREATE TABLE IF NOT EXISTS sync_state (
  source VARCHAR(32) PRIMARY KEY,
  active_generation BIGINT NULL,
  in_progress_generation BIGINT NULL,
  checkpoint VARCHAR(255) NOT NULL DEFAULT '',
  status ENUM('idle','running','active','failed') NOT NULL DEFAULT 'idle',
  version VARCHAR(255) NOT NULL DEFAULT '',
  last_error TEXT NULL,
  updated_at TIMESTAMP NOT NULL DEFAULT CURRENT_TIMESTAMP ON UPDATE CURRENT_TIMESTAMP
) CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_ai_ci;

CREATE TABLE IF NOT EXISTS source_works (
  source VARCHAR(32) NOT NULL,
  external_id VARCHAR(64) NOT NULL,
  generation BIGINT NOT NULL,
  title VARCHAR(512) NOT NULL,
  normalized_title VARCHAR(512) NOT NULL,
  release_year SMALLINT NULL,
  nsfw BOOLEAN NOT NULL DEFAULT FALSE,
  PRIMARY KEY (source, external_id, generation),
  INDEX ix_work_title (normalized_title(191)),
  INDEX ix_work_year (release_year)
) CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_ai_ci;

CREATE TABLE IF NOT EXISTS source_work_aliases (
  id BIGINT AUTO_INCREMENT PRIMARY KEY,
  source VARCHAR(32) NOT NULL,
  work_external_id VARCHAR(64) NOT NULL,
  generation BIGINT NOT NULL,
  alias_text VARCHAR(512) NOT NULL,
  normalized_alias VARCHAR(512) NOT NULL,
  UNIQUE KEY uq_work_alias (source, work_external_id, generation, normalized_alias(191)),
  INDEX ix_work_alias (normalized_alias(191)),
  FULLTEXT INDEX ft_work_alias (normalized_alias) WITH PARSER ngram
) CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_ai_ci;

CREATE TABLE IF NOT EXISTS source_characters (
  source VARCHAR(32) NOT NULL,
  external_id VARCHAR(64) NOT NULL,
  generation BIGINT NOT NULL,
  name VARCHAR(512) NOT NULL,
  normalized_name VARCHAR(512) NOT NULL,
  PRIMARY KEY (source, external_id, generation),
  INDEX ix_character_name (normalized_name(191))
) CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_ai_ci;

CREATE TABLE IF NOT EXISTS source_character_aliases (
  id BIGINT AUTO_INCREMENT PRIMARY KEY,
  source VARCHAR(32) NOT NULL,
  character_external_id VARCHAR(64) NOT NULL,
  generation BIGINT NOT NULL,
  alias_text VARCHAR(512) NOT NULL,
  normalized_alias VARCHAR(512) NOT NULL,
  UNIQUE KEY uq_character_alias (source, character_external_id, generation, normalized_alias(191)),
  INDEX ix_character_alias (normalized_alias(191)),
  FULLTEXT INDEX ft_character_alias (normalized_alias) WITH PARSER ngram
) CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_ai_ci;

CREATE TABLE IF NOT EXISTS source_character_works (
  source VARCHAR(32) NOT NULL,
  character_external_id VARCHAR(64) NOT NULL,
  work_external_id VARCHAR(64) NOT NULL,
  generation BIGINT NOT NULL,
  role VARCHAR(32) NOT NULL DEFAULT '',
  relation_release_year SMALLINT NULL,
  PRIMARY KEY (source, character_external_id, work_external_id, generation),
  INDEX ix_relation_work (source, work_external_id, generation)
) CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_ai_ci;

CREATE TABLE IF NOT EXISTS import_jobs (
  id BIGINT AUTO_INCREMENT PRIMARY KEY,
  workbook_fingerprint CHAR(64) NOT NULL,
  sheet_name VARCHAR(255) NOT NULL,
  respondent_count INT NOT NULL,
  nomination_count INT NOT NULL,
  created_at TIMESTAMP NOT NULL DEFAULT CURRENT_TIMESTAMP,
  INDEX ix_import_workbook (workbook_fingerprint, sheet_name)
) CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_ai_ci;

CREATE TABLE IF NOT EXISTS nominations (
  import_job_id BIGINT NOT NULL,
  sheet_row INT NOT NULL,
  sheet_column INT NOT NULL,
  submitter VARCHAR(255) NOT NULL,
  slot_number INT NOT NULL,
  is_primary BOOLEAN NOT NULL,
  raw_text VARCHAR(1024) NOT NULL,
  normalized_text VARCHAR(1024) NOT NULL,
  status VARCHAR(32) NOT NULL,
  candidate_id VARCHAR(64) NULL,
  duplicate_within_submitter BOOLEAN NOT NULL DEFAULT FALSE,
  PRIMARY KEY (import_job_id, sheet_row, sheet_column),
  CONSTRAINT fk_nomination_import FOREIGN KEY (import_job_id) REFERENCES import_jobs(id) ON DELETE CASCADE
) CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_ai_ci;

CREATE TABLE IF NOT EXISTS global_alias_overrides (
  normalized_raw VARCHAR(512) PRIMARY KEY,
  source VARCHAR(32) NOT NULL,
  character_external_id VARCHAR(64) NOT NULL,
  character_name VARCHAR(512) NOT NULL,
  work_external_id VARCHAR(64) NOT NULL DEFAULT '',
  work_title VARCHAR(512) NOT NULL,
  earliest_year SMALLINT NULL,
  evidence_url VARCHAR(2048) NOT NULL DEFAULT '',
  updated_at TIMESTAMP NOT NULL DEFAULT CURRENT_TIMESTAMP ON UPDATE CURRENT_TIMESTAMP
) CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_ai_ci;

CREATE TABLE IF NOT EXISTS row_overrides (
  workbook_fingerprint CHAR(64) NOT NULL,
  sheet_name VARCHAR(255) NOT NULL,
  sheet_row INT NOT NULL,
  sheet_column INT NOT NULL,
  source VARCHAR(32) NOT NULL,
  character_external_id VARCHAR(64) NOT NULL,
  character_name VARCHAR(512) NOT NULL,
  work_external_id VARCHAR(64) NOT NULL DEFAULT '',
  work_title VARCHAR(512) NOT NULL,
  earliest_year SMALLINT NULL,
  evidence_url VARCHAR(2048) NOT NULL DEFAULT '',
  ignored BOOLEAN NOT NULL DEFAULT FALSE,
  updated_at TIMESTAMP NOT NULL DEFAULT CURRENT_TIMESTAMP ON UPDATE CURRENT_TIMESTAMP,
  PRIMARY KEY (workbook_fingerprint, sheet_name, sheet_row, sheet_column)
) CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_ai_ci;

CREATE TABLE IF NOT EXISTS review_audit (
  id BIGINT AUTO_INCREMENT PRIMARY KEY,
  workbook_fingerprint CHAR(64) NOT NULL,
  sheet_name VARCHAR(255) NOT NULL,
  sheet_row INT NOT NULL,
  sheet_column INT NOT NULL,
  raw_text VARCHAR(1024) NOT NULL,
  decision VARCHAR(32) NOT NULL,
  candidate_id VARCHAR(64) NOT NULL DEFAULT '',
  character_name VARCHAR(512) NOT NULL DEFAULT '',
  work_title VARCHAR(512) NOT NULL DEFAULT '',
  confirmed_year SMALLINT NULL,
  evidence_url VARCHAR(2048) NOT NULL DEFAULT '',
  save_scope VARCHAR(32) NOT NULL,
  created_at TIMESTAMP NOT NULL DEFAULT CURRENT_TIMESTAMP
) CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_ai_ci;

CREATE TABLE IF NOT EXISTS web_evidence (
  id BIGINT AUTO_INCREMENT PRIMARY KEY,
  normalized_query VARCHAR(1024) NOT NULL,
  url VARCHAR(2048) NOT NULL,
  domain_name VARCHAR(255) NOT NULL,
  result_title VARCHAR(1024) NOT NULL,
  snippet TEXT NOT NULL,
  tavily_score DECIMAL(6,5) NOT NULL,
  accepted BOOLEAN NOT NULL DEFAULT FALSE,
  fetched_at TIMESTAMP NOT NULL DEFAULT CURRENT_TIMESTAMP,
  INDEX ix_evidence_query (normalized_query(191))
) CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_ai_ci;
