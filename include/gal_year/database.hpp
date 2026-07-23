#pragma once

#include "gal_year/config.hpp"
#include "gal_year/models.hpp"

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace gal_year {

class Database {
 public:
  explicit Database(DatabaseConfig config);
  ~Database();
  Database(Database&&) noexcept;
  Database& operator=(Database&&) noexcept;
  Database(const Database&) = delete;
  Database& operator=(const Database&) = delete;

  bool available() const;
  void connect(bool withoutSchema = false);
  void initialize(const std::filesystem::path& migrationsDirectory);
  void exportSnapshot(const std::filesystem::path& output) const;
  void importSnapshot(const std::filesystem::path& input);

  std::optional<Candidate> rowOverride(const Nomination& nomination);
  std::vector<Candidate> globalAliasCandidates(const std::string& normalizedRaw);
  std::vector<Candidate> supplementalCandidates(const std::string& normalizedRaw);
  void saveSupplement(const std::string& normalizedRaw, const Candidate& candidate);
  void saveWebEvidence(const WebEvidence& evidence);
  std::vector<Candidate> findCandidates(const std::string& characterNormalized,
                                        const std::optional<std::string>& workNormalized);
  void saveImport(const AnalysisResult& result);
  void saveReviewDecision(const ReviewDecision& decision);

  std::int64_t beginGeneration(const std::string& source, const std::string& checkpoint = {});
  std::optional<std::int64_t> inProgressGeneration(const std::string& source);
  void updateCheckpoint(const std::string& source, std::int64_t generation,
                        const std::string& checkpoint);
  std::string checkpoint(const std::string& source);
  void activateGeneration(const std::string& source, std::int64_t generation,
                          const std::string& version);
  void failGeneration(const std::string& source, std::int64_t generation,
                      const std::string& error);

  void upsertWork(const std::string& source, const std::string& externalId,
                  const std::string& title, const std::vector<std::string>& aliases,
                  std::optional<int> releaseYear, bool nsfw, std::int64_t generation);
  void upsertCharacter(const std::string& source, const std::string& externalId,
                       const std::string& name, const std::vector<std::string>& aliases,
                       std::int64_t generation);
  void upsertRelation(const std::string& source, const std::string& characterId,
                      const std::string& workId, const std::string& role,
                      std::optional<int> releaseYear, std::int64_t generation);

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace gal_year
