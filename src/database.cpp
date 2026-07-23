#include "gal_year/database.hpp"

#include "gal_year/text.hpp"

#ifdef GAL_YEAR_HAS_MYSQL
#include <mysql/jdbc.h>
#endif

#include <algorithm>
#include <chrono>
#include <fstream>
#include <iomanip>
#include <map>
#include <new>
#include <regex>
#include <sstream>
#include <stdexcept>

namespace gal_year {

struct Database::Impl {
  explicit Impl(DatabaseConfig value) : config(std::move(value)) {}
  DatabaseConfig config;
#ifdef GAL_YEAR_HAS_MYSQL
  sql::mysql::MySQL_Driver* driver{};
  std::unique_ptr<sql::Connection> connection;
#endif
};

namespace {

#ifdef GAL_YEAR_HAS_MYSQL
void requireConnection(sql::Connection* connection) {
  if (!connection || connection->isClosed()) throw std::runtime_error("MySQL 尚未连接");
}

std::optional<int> nullableYear(sql::ResultSet& rows, const std::string& name) {
  const auto value = rows.getInt(name);
  if (rows.wasNull()) return std::nullopt;
  return value;
}

Candidate candidateFromRow(sql::ResultSet& row) {
  Candidate candidate;
  candidate.source = row.getString("source").asStdString();
  candidate.characterExternalId = row.getString("character_external_id").asStdString();
  candidate.characterName = row.getString("character_name").asStdString();
  candidate.workExternalId = row.getString("work_external_id").asStdString();
  candidate.workTitle = row.getString("work_title").asStdString();
  candidate.earliestYear = nullableYear(row, "earliest_year");
  candidate.evidenceUrl = row.getString("evidence_url").asStdString();
  candidate.candidateId = makeCandidateId(candidate.source, candidate.characterExternalId,
                                           candidate.workExternalId);
  return candidate;
}

std::vector<std::string> splitStatements(const std::string& script) {
  std::vector<std::string> statements;
  std::string current;
  bool single = false;
  bool dbl = false;
  for (std::size_t i = 0; i < script.size(); ++i) {
    const char ch = script[i];
    if (ch == '\'' && !dbl && (i == 0 || script[i - 1] != '\\')) single = !single;
    if (ch == '"' && !single && (i == 0 || script[i - 1] != '\\')) dbl = !dbl;
    if (ch == ';' && !single && !dbl) {
      if (current.find_first_not_of(" \t\r\n") != std::string::npos) statements.push_back(current);
      current.clear();
    } else {
      current.push_back(ch);
    }
  }
  if (current.find_first_not_of(" \t\r\n") != std::string::npos) statements.push_back(current);
  return statements;
}
#endif

}  // namespace

Database::Database(DatabaseConfig config) : impl_(std::make_unique<Impl>(std::move(config))) {}
Database::~Database() = default;
Database::Database(Database&&) noexcept = default;
Database& Database::operator=(Database&&) noexcept = default;

bool Database::available() const {
#ifdef GAL_YEAR_HAS_MYSQL
  return impl_->connection && !impl_->connection->isClosed();
#else
  return false;
#endif
}

void Database::connect(bool withoutSchema) {
#ifdef GAL_YEAR_HAS_MYSQL
  try {
    impl_->driver = sql::mysql::get_mysql_driver_instance();
    sql::ConnectOptionsMap options;
    options[OPT_HOSTNAME] = impl_->config.host;
    options[OPT_PORT] = static_cast<int>(impl_->config.port);
    options[OPT_USERNAME] = impl_->config.user;
    options[OPT_PASSWORD] = impl_->config.password;
    if (!impl_->config.pluginDirectory.empty()) {
      options[OPT_PLUGIN_DIR] = impl_->config.pluginDirectory;
    }
    if (!withoutSchema) options[OPT_SCHEMA] = impl_->config.name;
    impl_->connection.reset(impl_->driver->connect(options));
  } catch (const std::bad_alloc&) {
    throw std::runtime_error(
        "MySQL Connector/C++ 连接失败（内部 bad_alloc）。请确认使用 Release 构建，且 Connector "
        "认证插件目录有效；也可通过 MYSQL_PLUGIN_DIR 显式指定 lib64/plugin 目录");
  }
#else
  (void)withoutSchema;
  throw std::runtime_error("当前构建未启用 MySQL Connector/C++");
#endif
}

void Database::initialize(const std::filesystem::path& migrationsDirectory) {
#ifdef GAL_YEAR_HAS_MYSQL
  if (!std::regex_match(impl_->config.name, std::regex("[A-Za-z0-9_]+"))) {
    throw std::runtime_error("数据库名只能包含字母、数字和下划线");
  }
  connect(true);
  {
    std::unique_ptr<sql::Statement> statement(impl_->connection->createStatement());
    statement->execute("CREATE DATABASE IF NOT EXISTS `" + impl_->config.name +
                       "` CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_ai_ci");
  }
  impl_->connection->setSchema(impl_->config.name);
  std::unique_ptr<sql::Statement> statement(impl_->connection->createStatement());
  statement->execute("CREATE TABLE IF NOT EXISTS schema_migrations (version VARCHAR(128) PRIMARY KEY, applied_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP)");
  std::vector<std::filesystem::path> migrations;
  for (const auto& entry : std::filesystem::directory_iterator(migrationsDirectory)) {
    if (entry.path().extension() == ".sql") migrations.push_back(entry.path());
  }
  std::sort(migrations.begin(), migrations.end());
  for (const auto& path : migrations) {
    const auto version = path.filename().string();
    std::unique_ptr<sql::PreparedStatement> check(impl_->connection->prepareStatement(
        "SELECT COUNT(*) FROM schema_migrations WHERE version=?"));
    check->setString(1, version);
    std::unique_ptr<sql::ResultSet> found(check->executeQuery());
    found->next();
    if (found->getInt(1) > 0) continue;
    std::ifstream stream(path, std::ios::binary);
    std::ostringstream buffer;
    buffer << stream.rdbuf();
    impl_->connection->setAutoCommit(false);
    try {
      for (const auto& sql : splitStatements(buffer.str())) statement->execute(sql);
      std::unique_ptr<sql::PreparedStatement> mark(impl_->connection->prepareStatement(
          "INSERT INTO schema_migrations(version) VALUES(?)"));
      mark->setString(1, version);
      mark->executeUpdate();
      impl_->connection->commit();
    } catch (...) {
      impl_->connection->rollback();
      impl_->connection->setAutoCommit(true);
      throw;
    }
    impl_->connection->setAutoCommit(true);
  }
#else
  (void)migrationsDirectory;
  throw std::runtime_error("当前构建未启用 MySQL Connector/C++");
#endif
}

void Database::exportSnapshot(const std::filesystem::path& output) const {
#ifdef GAL_YEAR_HAS_MYSQL
  requireConnection(impl_->connection.get());
  const std::vector<std::string> tables = {
      "sync_state", "source_works", "source_work_aliases", "source_characters",
      "source_character_aliases", "source_character_works", "global_alias_overrides",
      "supplemental_entries"};
  std::ofstream stream(output, std::ios::binary);
  if (!stream) throw std::runtime_error("无法创建快照文件: " + output.string());
  stream << "-- gal-year database snapshot v1\n"
         << "-- database=" << impl_->config.name << "\n"
         << "-- generated_at=" << std::chrono::system_clock::to_time_t(
                std::chrono::system_clock::now()) << "\n"
         << "SET NAMES utf8mb4;\nSET FOREIGN_KEY_CHECKS=0;\n";
  auto quote = [](const std::string& value) {
    std::string result;
    result.reserve(value.size() + 2);
    result.push_back('\'');
    for (const char ch : value) {
      if (ch == '\\' || ch == '\'') result.push_back('\\');
      result.push_back(ch);
    }
    result.push_back('\'');
    return result;
  };
  for (const auto& table : tables) {
    stream << "TRUNCATE TABLE `" << table << "`;\n";
    std::unique_ptr<sql::Statement> statement(impl_->connection->createStatement());
    std::unique_ptr<sql::ResultSet> rows(statement->executeQuery("SELECT * FROM `" + table + "`"));
    sql::ResultSetMetaData* metadata = rows->getMetaData();
    const auto count = metadata->getColumnCount();
    while (rows->next()) {
      stream << "INSERT INTO `" << table << "` VALUES (";
      for (unsigned i = 1; i <= count; ++i) {
        if (i > 1) stream << ',';
        if (rows->isNull(i)) stream << "NULL";
        else stream << quote(rows->getString(i).asStdString());
      }
      stream << ");\n";
    }
  }
  stream << "SET FOREIGN_KEY_CHECKS=1;\n";
  if (!stream) throw std::runtime_error("写入快照失败: " + output.string());
#else
  (void)output;
  throw std::runtime_error("当前构建未启用 MySQL Connector/C++");
#endif
}

void Database::importSnapshot(const std::filesystem::path& input) {
#ifdef GAL_YEAR_HAS_MYSQL
  requireConnection(impl_->connection.get());
  std::ifstream stream(input, std::ios::binary);
  if (!stream) throw std::runtime_error("无法打开快照文件: " + input.string());
  std::ostringstream buffer;
  buffer << stream.rdbuf();
  const auto script = buffer.str();
  if (script.find("-- gal-year database snapshot v1") == std::string::npos) {
    throw std::runtime_error("快照格式不受支持或缺少版本标记");
  }
  std::unique_ptr<sql::Statement> statement(impl_->connection->createStatement());
  impl_->connection->setAutoCommit(false);
  try {
    for (const auto& sql : splitStatements(script)) statement->execute(sql);
    impl_->connection->commit();
    impl_->connection->setAutoCommit(true);
  } catch (...) {
    impl_->connection->rollback();
    impl_->connection->setAutoCommit(true);
    throw;
  }
#else
  (void)input;
  throw std::runtime_error("当前构建未启用 MySQL Connector/C++");
#endif
}

std::optional<Candidate> Database::rowOverride(const Nomination& nomination) {
#ifdef GAL_YEAR_HAS_MYSQL
  requireConnection(impl_->connection.get());
  std::unique_ptr<sql::PreparedStatement> query(impl_->connection->prepareStatement(
      "SELECT source,character_external_id,character_name,work_external_id,work_title,earliest_year,evidence_url,ignored "
      "FROM row_overrides WHERE workbook_fingerprint=? AND sheet_name=? AND sheet_row=? AND sheet_column=?"));
  query->setString(1, nomination.workbookFingerprint);
  query->setString(2, nomination.sheetName);
  query->setUInt(3, nomination.row);
  query->setUInt(4, nomination.column);
  std::unique_ptr<sql::ResultSet> rows(query->executeQuery());
  if (!rows->next()) return std::nullopt;
  if (rows->getBoolean("ignored")) {
    Candidate ignored;
    ignored.source = "ignored";
    ignored.reason = "人工设置为忽略";
    return ignored;
  }
  auto candidate = candidateFromRow(*rows);
  candidate.score = 1.0;
  candidate.reason = "当前工作簿人工复核";
  return candidate;
#else
  (void)nomination;
  return std::nullopt;
#endif
}

std::vector<Candidate> Database::globalAliasCandidates(const std::string& normalizedRaw) {
  std::vector<Candidate> result;
#ifdef GAL_YEAR_HAS_MYSQL
  requireConnection(impl_->connection.get());
  std::unique_ptr<sql::PreparedStatement> query(impl_->connection->prepareStatement(
      "SELECT source,character_external_id,character_name,work_external_id,work_title,earliest_year,evidence_url "
      "FROM global_alias_overrides WHERE normalized_raw=?"));
  query->setString(1, normalizedRaw);
  std::unique_ptr<sql::ResultSet> rows(query->executeQuery());
  while (rows->next()) {
    auto candidate = candidateFromRow(*rows);
    candidate.score = 1.0;
    candidate.reason = "人工全局别名";
    result.push_back(std::move(candidate));
  }
#else
  (void)normalizedRaw;
#endif
  return result;
}

std::vector<Candidate> Database::supplementalCandidates(const std::string& normalizedRaw) {
  std::vector<Candidate> result;
#ifdef GAL_YEAR_HAS_MYSQL
  requireConnection(impl_->connection.get());
  std::unique_ptr<sql::PreparedStatement> query(impl_->connection->prepareStatement(
      "SELECT source,character_external_id,character_name,work_external_id,work_title,earliest_year,evidence_url,score,reason "
      "FROM supplemental_entries WHERE normalized_raw=? ORDER BY score DESC LIMIT 10"));
  query->setString(1, normalizedRaw);
  std::unique_ptr<sql::ResultSet> rows(query->executeQuery());
  while (rows->next()) {
    auto candidate = candidateFromRow(*rows);
    candidate.score = rows->getDouble("score");
    candidate.reason = rows->getString("reason").asStdString();
    result.push_back(std::move(candidate));
  }
#else
  (void)normalizedRaw;
#endif
  return result;
}

void Database::saveSupplement(const std::string& normalizedRaw, const Candidate& candidate) {
#ifdef GAL_YEAR_HAS_MYSQL
  requireConnection(impl_->connection.get());
  if (!candidate.earliestYear || candidate.characterName.empty() || candidate.workTitle.empty()) return;
  std::unique_ptr<sql::PreparedStatement> statement(impl_->connection->prepareStatement(
      "INSERT INTO supplemental_entries(normalized_raw,source,character_external_id,character_name,work_external_id,work_title,earliest_year,score,evidence_url,reason) "
      "VALUES(?,?,?,?,?,?,?,?,?,?) ON DUPLICATE KEY UPDATE character_name=VALUES(character_name),work_title=VALUES(work_title),earliest_year=VALUES(earliest_year),score=VALUES(score),evidence_url=VALUES(evidence_url),reason=VALUES(reason)"));
  statement->setString(1, normalizedRaw);
  statement->setString(2, candidate.source);
  statement->setString(3, candidate.characterExternalId);
  statement->setString(4, candidate.characterName);
  statement->setString(5, candidate.workExternalId);
  statement->setString(6, candidate.workTitle);
  statement->setInt(7, *candidate.earliestYear);
  statement->setDouble(8, candidate.score);
  statement->setString(9, candidate.evidenceUrl);
  statement->setString(10, candidate.reason);
  statement->executeUpdate();
#else
  (void)normalizedRaw;
  (void)candidate;
#endif
}

void Database::saveWebEvidence(const WebEvidence& evidence) {
#ifdef GAL_YEAR_HAS_MYSQL
  requireConnection(impl_->connection.get());
  std::unique_ptr<sql::PreparedStatement> statement(impl_->connection->prepareStatement(
      "INSERT INTO web_evidence(normalized_query,url,domain_name,source_family,result_title,"
      "snippet,matched_character,matched_work,extracted_year,evidence_grade,decision_reason,"
      "tavily_score,accepted) VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?)"));
  statement->setString(1, evidence.normalizedQuery);
  statement->setString(2, evidence.url);
  statement->setString(3, evidence.domain);
  statement->setString(4, evidence.sourceFamily);
  statement->setString(5, evidence.title);
  statement->setString(6, evidence.snippet);
  statement->setString(7, evidence.matchedCharacter);
  statement->setString(8, evidence.matchedWork);
  if (evidence.extractedYear) statement->setInt(9, *evidence.extractedYear);
  else statement->setNull(9, sql::DataType::SMALLINT);
  statement->setString(10, std::string(toString(evidence.grade)));
  statement->setString(11, evidence.decisionReason);
  statement->setDouble(12, evidence.score);
  statement->setBoolean(13, evidence.accepted);
  statement->executeUpdate();
#else
  (void)evidence;
#endif
}

std::vector<Candidate> Database::findCandidates(const std::string& characterNormalized,
                                                const std::optional<std::string>& workNormalized) {
  std::vector<Candidate> result;
#ifdef GAL_YEAR_HAS_MYSQL
  requireConnection(impl_->connection.get());
  auto appendRows = [&](sql::ResultSet& rows, bool exact) {
    while (rows.next()) {
      const std::string source = rows.getString("source").asStdString();
      const std::string characterId = rows.getString("external_id").asStdString();
      const std::string characterName = rows.getString("name").asStdString();
      const auto generation = rows.getInt64("generation");
      if (workNormalized && !workNormalized->empty()) {
        std::unique_ptr<sql::PreparedStatement> verify(impl_->connection->prepareStatement(
            "SELECT COUNT(*) FROM source_character_works cw JOIN source_work_aliases wa "
            "ON wa.source=cw.source AND wa.work_external_id=cw.work_external_id AND wa.generation=cw.generation "
            "WHERE cw.source=? AND cw.character_external_id=? AND cw.generation=? AND wa.normalized_alias=?"));
        verify->setString(1, source);
        verify->setString(2, characterId);
        verify->setInt64(3, generation);
        verify->setString(4, *workNormalized);
        std::unique_ptr<sql::ResultSet> verified(verify->executeQuery());
        verified->next();
        if (verified->getInt(1) == 0) continue;
      }
      std::unique_ptr<sql::PreparedStatement> earliest(impl_->connection->prepareStatement(
          "SELECT w.external_id,w.title,COALESCE(cw.relation_release_year,w.release_year) AS y "
          "FROM source_character_works cw JOIN source_works w ON w.source=cw.source AND w.external_id=cw.work_external_id AND w.generation=cw.generation "
          "WHERE cw.source=? AND cw.character_external_id=? AND cw.generation=? "
          "AND COALESCE(cw.relation_release_year,w.release_year) IS NOT NULL ORDER BY y,w.external_id LIMIT 1"));
      earliest->setString(1, source);
      earliest->setString(2, characterId);
      earliest->setInt64(3, generation);
      std::unique_ptr<sql::ResultSet> work(earliest->executeQuery());
      Candidate candidate;
      candidate.source = source;
      candidate.characterExternalId = characterId;
      candidate.characterName = characterName;
      if (work->next()) {
        candidate.workExternalId = work->getString("external_id").asStdString();
        candidate.workTitle = work->getString("title").asStdString();
        candidate.earliestYear = work->getInt("y");
      }
      if (exact) {
        candidate.score = workNormalized ? 0.98 : 0.92;
        candidate.reason = workNormalized ? "角色与作品别名精确匹配" : "角色别名精确匹配";
      } else {
        const auto relevance = rows.getDouble("relevance");
        const auto relevanceBonus = relevance > 1.6 ? 0.16 : relevance / 10.0;
        candidate.score = workNormalized ? 0.91 : 0.72 + relevanceBonus;
        candidate.reason = workNormalized ? "角色 ngram 模糊候选经真实作品关系验证"
                                          : "角色 ngram 模糊候选，需要进一步消歧";
      }
      candidate.evidenceUrl = source == "vndb" ? "https://vndb.org/" + characterId
                                                : "https://bangumi.tv/character/" + characterId;
      candidate.candidateId = makeCandidateId(source, characterId, candidate.workExternalId);
      result.push_back(std::move(candidate));
    }
  };

  std::unique_ptr<sql::PreparedStatement> exactQuery(impl_->connection->prepareStatement(
      "SELECT DISTINCT c.source,c.external_id,c.name,c.generation,1.0 AS relevance "
      "FROM source_character_aliases a JOIN source_characters c ON c.source=a.source AND c.external_id=a.character_external_id AND c.generation=a.generation "
      "JOIN sync_state s ON s.source=c.source AND s.active_generation=c.generation "
      "WHERE a.normalized_alias=? LIMIT 30"));
  exactQuery->setString(1, characterNormalized);
  std::unique_ptr<sql::ResultSet> exactRows(exactQuery->executeQuery());
  appendRows(*exactRows, true);

  if (result.empty() && characterNormalized.size() >= 2) {
    std::unique_ptr<sql::PreparedStatement> fuzzyQuery(impl_->connection->prepareStatement(
        "SELECT c.source,c.external_id,c.name,c.generation,MAX(MATCH(a.normalized_alias) AGAINST(? IN NATURAL LANGUAGE MODE)) AS relevance "
        "FROM source_character_aliases a JOIN source_characters c ON c.source=a.source AND c.external_id=a.character_external_id AND c.generation=a.generation "
        "JOIN sync_state s ON s.source=c.source AND s.active_generation=c.generation "
        "WHERE MATCH(a.normalized_alias) AGAINST(? IN NATURAL LANGUAGE MODE) "
        "GROUP BY c.source,c.external_id,c.name,c.generation ORDER BY relevance DESC LIMIT 30"));
    fuzzyQuery->setString(1, characterNormalized);
    fuzzyQuery->setString(2, characterNormalized);
    std::unique_ptr<sql::ResultSet> fuzzyRows(fuzzyQuery->executeQuery());
    appendRows(*fuzzyRows, false);
  }
#else
  (void)characterNormalized;
  (void)workNormalized;
#endif
  return result;
}

void Database::saveImport(const AnalysisResult& result) {
#ifdef GAL_YEAR_HAS_MYSQL
  requireConnection(impl_->connection.get());
  impl_->connection->setAutoCommit(false);
  try {
    std::unique_ptr<sql::PreparedStatement> job(impl_->connection->prepareStatement(
        "INSERT INTO import_jobs(workbook_fingerprint,sheet_name,respondent_count,nomination_count) VALUES(?,?,?,?)"));
    job->setString(1, result.workbookFingerprint); job->setString(2, result.sheetName);
    job->setUInt(3, static_cast<unsigned>(result.respondentCount));
    job->setUInt(4, static_cast<unsigned>(result.nominationCellCount));
    job->executeUpdate();
    std::unique_ptr<sql::Statement> idQuery(impl_->connection->createStatement());
    std::unique_ptr<sql::ResultSet> idRows(idQuery->executeQuery("SELECT LAST_INSERT_ID()"));
    idRows->next();
    const auto importId = idRows->getInt64(1);
    std::unique_ptr<sql::PreparedStatement> insert(impl_->connection->prepareStatement(
        "INSERT INTO nominations(import_job_id,sheet_row,sheet_column,submitter,slot_number,is_primary,raw_text,normalized_text,status,candidate_id,duplicate_within_submitter) "
        "VALUES(?,?,?,?,?,?,?,?,?,?,?)"));
    for (const auto& resolution : result.resolutions) {
      insert->setInt64(1, importId); insert->setUInt(2, resolution.nomination.row);
      insert->setUInt(3, resolution.nomination.column); insert->setString(4, resolution.nomination.submitter);
      insert->setUInt(5, resolution.nomination.slot); insert->setBoolean(6, resolution.nomination.primary);
      insert->setString(7, resolution.nomination.rawText); insert->setString(8, resolution.nomination.normalizedText);
      insert->setString(9, std::string(toString(resolution.status)));
      insert->setString(10, resolution.selected ? resolution.selected->candidateId : "");
      insert->setBoolean(11, resolution.duplicateWithinSubmitter); insert->executeUpdate();
    }
    impl_->connection->commit();
  } catch (...) {
    impl_->connection->rollback(); impl_->connection->setAutoCommit(true); throw;
  }
  impl_->connection->setAutoCommit(true);
#else
  (void)result;
#endif
}

void Database::saveReviewDecision(const ReviewDecision& decision) {
#ifdef GAL_YEAR_HAS_MYSQL
  requireConnection(impl_->connection.get());
  std::unique_ptr<sql::PreparedStatement> audit(impl_->connection->prepareStatement(
      "INSERT INTO review_audit(workbook_fingerprint,sheet_name,sheet_row,sheet_column,raw_text,decision,candidate_id,character_name,work_title,confirmed_year,evidence_url,save_scope) "
      "VALUES(?,?,?,?,?,?,?,?,?,?,?,?)"));
  audit->setString(1, decision.workbookFingerprint); audit->setString(2, decision.sheetName);
  audit->setUInt(3, decision.row); audit->setUInt(4, decision.column); audit->setString(5, decision.rawText);
  audit->setString(6, decision.decision); audit->setString(7, decision.candidateId);
  audit->setString(8, decision.characterName); audit->setString(9, decision.workTitle);
  if (decision.year) audit->setInt(10, *decision.year); else audit->setNull(10, sql::DataType::SMALLINT);
  audit->setString(11, decision.evidenceUrl); audit->setString(12, decision.saveScope); audit->executeUpdate();

  const bool ignored = decision.decision == "ignore";
  const auto source = decision.decision == "manual" ? "manual" : "review";
  const auto characterId = decision.candidateId.empty() ? sha256Text(decision.characterName).substr(0, 24)
                                                        : decision.candidateId;
  bool globalConflict = false;
  if (decision.saveScope == "global_alias" && !ignored) {
    std::unique_ptr<sql::PreparedStatement> existing(impl_->connection->prepareStatement(
        "SELECT character_external_id FROM global_alias_overrides WHERE normalized_raw=?"));
    existing->setString(1, normalizeText(decision.rawText));
    std::unique_ptr<sql::ResultSet> row(existing->executeQuery());
    globalConflict = row->next() && row->getString(1).asStdString() != characterId;
    if (!globalConflict) {
      std::unique_ptr<sql::PreparedStatement> upsert(impl_->connection->prepareStatement(
          "INSERT INTO global_alias_overrides(normalized_raw,source,character_external_id,character_name,work_external_id,work_title,earliest_year,evidence_url) "
          "VALUES(?,?,?,?,?,?,?,?) ON DUPLICATE KEY UPDATE character_name=VALUES(character_name),work_title=VALUES(work_title),earliest_year=VALUES(earliest_year),evidence_url=VALUES(evidence_url)"));
      upsert->setString(1, normalizeText(decision.rawText)); upsert->setString(2, source);
      upsert->setString(3, characterId); upsert->setString(4, decision.characterName);
      upsert->setString(5, ""); upsert->setString(6, decision.workTitle);
      if (decision.year) upsert->setInt(7, *decision.year); else upsert->setNull(7, sql::DataType::SMALLINT);
      upsert->setString(8, decision.evidenceUrl); upsert->executeUpdate();
    }
  }
  if (decision.saveScope != "global_alias" || ignored || globalConflict) {
    std::unique_ptr<sql::PreparedStatement> upsert(impl_->connection->prepareStatement(
        "INSERT INTO row_overrides(workbook_fingerprint,sheet_name,sheet_row,sheet_column,source,character_external_id,character_name,work_external_id,work_title,earliest_year,evidence_url,ignored) "
        "VALUES(?,?,?,?,?,?,?,?,?,?,?,?) ON DUPLICATE KEY UPDATE source=VALUES(source),character_external_id=VALUES(character_external_id),character_name=VALUES(character_name),work_title=VALUES(work_title),earliest_year=VALUES(earliest_year),evidence_url=VALUES(evidence_url),ignored=VALUES(ignored)"));
    upsert->setString(1, decision.workbookFingerprint); upsert->setString(2, decision.sheetName);
    upsert->setUInt(3, decision.row); upsert->setUInt(4, decision.column); upsert->setString(5, source);
    upsert->setString(6, characterId); upsert->setString(7, decision.characterName);
    upsert->setString(8, ""); upsert->setString(9, decision.workTitle);
    if (decision.year) upsert->setInt(10, *decision.year); else upsert->setNull(10, sql::DataType::SMALLINT);
    upsert->setString(11, decision.evidenceUrl); upsert->setBoolean(12, ignored); upsert->executeUpdate();
  }
#else
  (void)decision;
  throw std::runtime_error("当前构建未启用 MySQL Connector/C++");
#endif
}

std::int64_t Database::beginGeneration(const std::string& source, const std::string& checkpointValue) {
  const auto generation = std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::system_clock::now().time_since_epoch()).count();
#ifdef GAL_YEAR_HAS_MYSQL
  requireConnection(impl_->connection.get());
  std::unique_ptr<sql::PreparedStatement> query(impl_->connection->prepareStatement(
      "INSERT INTO sync_state(source,in_progress_generation,checkpoint,status,last_error) VALUES(?,?,?,'running',NULL) "
      "ON DUPLICATE KEY UPDATE in_progress_generation=VALUES(in_progress_generation),checkpoint=VALUES(checkpoint),status='running',last_error=NULL"));
  query->setString(1, source); query->setInt64(2, generation); query->setString(3, checkpointValue);
  query->executeUpdate();
#else
  (void)source; (void)checkpointValue;
#endif
  return generation;
}

std::optional<std::int64_t> Database::inProgressGeneration(const std::string& source) {
#ifdef GAL_YEAR_HAS_MYSQL
  requireConnection(impl_->connection.get());
  std::unique_ptr<sql::PreparedStatement> query(impl_->connection->prepareStatement(
      "SELECT in_progress_generation FROM sync_state WHERE source=? AND status IN ('running','failed')"));
  query->setString(1, source);
  std::unique_ptr<sql::ResultSet> rows(query->executeQuery());
  if (!rows->next()) return std::nullopt;
  const auto generation = rows->getInt64(1);
  if (rows->wasNull()) return std::nullopt;
  return generation;
#else
  (void)source;
  return std::nullopt;
#endif
}

void Database::updateCheckpoint(const std::string& source, std::int64_t generation,
                                const std::string& value) {
#ifdef GAL_YEAR_HAS_MYSQL
  std::unique_ptr<sql::PreparedStatement> query(impl_->connection->prepareStatement(
      "UPDATE sync_state SET checkpoint=? WHERE source=? AND in_progress_generation=?"));
  query->setString(1, value); query->setString(2, source); query->setInt64(3, generation); query->executeUpdate();
#else
  (void)source; (void)generation; (void)value;
#endif
}

std::string Database::checkpoint(const std::string& source) {
#ifdef GAL_YEAR_HAS_MYSQL
  std::unique_ptr<sql::PreparedStatement> query(impl_->connection->prepareStatement(
      "SELECT checkpoint FROM sync_state WHERE source=?"));
  query->setString(1, source); std::unique_ptr<sql::ResultSet> rows(query->executeQuery());
  if (rows->next()) return rows->getString(1).asStdString();
#else
  (void)source;
#endif
  return {};
}

void Database::activateGeneration(const std::string& source, std::int64_t generation,
                                  const std::string& version) {
#ifdef GAL_YEAR_HAS_MYSQL
  std::unique_ptr<sql::PreparedStatement> query(impl_->connection->prepareStatement(
      "UPDATE sync_state SET active_generation=?,in_progress_generation=NULL,checkpoint='',status='active',version=?,last_error=NULL WHERE source=?"));
  query->setInt64(1, generation); query->setString(2, version); query->setString(3, source); query->executeUpdate();
#else
  (void)source; (void)generation; (void)version;
#endif
}

void Database::failGeneration(const std::string& source, std::int64_t generation,
                              const std::string& error) {
#ifdef GAL_YEAR_HAS_MYSQL
  std::unique_ptr<sql::PreparedStatement> query(impl_->connection->prepareStatement(
      "UPDATE sync_state SET status='failed',last_error=? WHERE source=? AND in_progress_generation=?"));
  query->setString(1, error); query->setString(2, source); query->setInt64(3, generation); query->executeUpdate();
#else
  (void)source; (void)generation; (void)error;
#endif
}

void Database::upsertWork(const std::string& source, const std::string& externalId,
                          const std::string& title, const std::vector<std::string>& aliases,
                          std::optional<int> releaseYear, bool nsfw, std::int64_t generation) {
#ifdef GAL_YEAR_HAS_MYSQL
  std::unique_ptr<sql::PreparedStatement> work(impl_->connection->prepareStatement(
      "INSERT INTO source_works(source,external_id,generation,title,normalized_title,release_year,nsfw) VALUES(?,?,?,?,?,?,?) "
      "ON DUPLICATE KEY UPDATE title=VALUES(title),normalized_title=VALUES(normalized_title),release_year=VALUES(release_year),nsfw=VALUES(nsfw)"));
  work->setString(1, source); work->setString(2, externalId); work->setInt64(3, generation);
  work->setString(4, title); work->setString(5, normalizeText(title));
  if (releaseYear) work->setInt(6, *releaseYear); else work->setNull(6, sql::DataType::SMALLINT);
  work->setBoolean(7, nsfw); work->executeUpdate();
  std::unique_ptr<sql::PreparedStatement> alias(impl_->connection->prepareStatement(
      "INSERT IGNORE INTO source_work_aliases(source,work_external_id,generation,alias_text,normalized_alias) VALUES(?,?,?,?,?)"));
  std::vector<std::string> all = aliases; all.push_back(title);
  for (const auto& value : all) if (!value.empty()) {
    alias->setString(1, source); alias->setString(2, externalId); alias->setInt64(3, generation);
    alias->setString(4, value); alias->setString(5, normalizeText(value)); alias->executeUpdate();
  }
#else
  (void)source; (void)externalId; (void)title; (void)aliases; (void)releaseYear; (void)nsfw; (void)generation;
#endif
}

void Database::upsertCharacter(const std::string& source, const std::string& externalId,
                               const std::string& name, const std::vector<std::string>& aliases,
                               std::int64_t generation) {
#ifdef GAL_YEAR_HAS_MYSQL
  std::unique_ptr<sql::PreparedStatement> character(impl_->connection->prepareStatement(
      "INSERT INTO source_characters(source,external_id,generation,name,normalized_name) VALUES(?,?,?,?,?) "
      "ON DUPLICATE KEY UPDATE name=VALUES(name),normalized_name=VALUES(normalized_name)"));
  character->setString(1, source); character->setString(2, externalId); character->setInt64(3, generation);
  character->setString(4, name); character->setString(5, normalizeText(name)); character->executeUpdate();
  std::unique_ptr<sql::PreparedStatement> alias(impl_->connection->prepareStatement(
      "INSERT IGNORE INTO source_character_aliases(source,character_external_id,generation,alias_text,normalized_alias) VALUES(?,?,?,?,?)"));
  std::vector<std::string> all = aliases; all.push_back(name);
  for (const auto& value : all) if (!value.empty()) {
    alias->setString(1, source); alias->setString(2, externalId); alias->setInt64(3, generation);
    alias->setString(4, value); alias->setString(5, normalizeText(value)); alias->executeUpdate();
  }
#else
  (void)source; (void)externalId; (void)name; (void)aliases; (void)generation;
#endif
}

void Database::upsertRelation(const std::string& source, const std::string& characterId,
                              const std::string& workId, const std::string& role,
                              std::optional<int> releaseYear, std::int64_t generation) {
#ifdef GAL_YEAR_HAS_MYSQL
  std::unique_ptr<sql::PreparedStatement> relation(impl_->connection->prepareStatement(
      "INSERT INTO source_character_works(source,character_external_id,work_external_id,generation,role,relation_release_year) VALUES(?,?,?,?,?,?) "
      "ON DUPLICATE KEY UPDATE role=VALUES(role),relation_release_year=VALUES(relation_release_year)"));
  relation->setString(1, source); relation->setString(2, characterId); relation->setString(3, workId);
  relation->setInt64(4, generation); relation->setString(5, role);
  if (releaseYear) relation->setInt(6, *releaseYear); else relation->setNull(6, sql::DataType::SMALLINT);
  relation->executeUpdate();
#else
  (void)source; (void)characterId; (void)workId; (void)role; (void)releaseYear; (void)generation;
#endif
}

}  // namespace gal_year
