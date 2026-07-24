#pragma once

#include "gal_year/config.hpp"
#include "gal_year/database.hpp"
#include "gal_year/http.hpp"
#include "gal_year/models.hpp"

#include <optional>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace gal_year {

class Matcher {
 public:
  Matcher(Database* database, const AppConfig& config);
  Resolution resolve(const Nomination& nomination);

 private:
  Database* database_{};
  const AppConfig& config_;
  std::optional<HttpClient> http_;
  bool tavilyDisabled_{};
  bool missingTavilyWarned_{};
  bool searxngDisabled_{};
  std::unordered_map<std::string, std::vector<WebSearchResult>> searxngCache_;

  std::vector<Candidate> localCandidates(const Nomination& nomination);
  std::vector<Candidate> onlineCandidates(const Nomination& nomination);
  std::vector<Candidate> freeEvidence(const Nomination& nomination,
                                      const std::vector<Candidate>& localCandidates);
  std::vector<Candidate> tavilyEvidence(const Nomination& nomination,
                                        const std::vector<Candidate>& localCandidates);
  Resolution choose(const Nomination& nomination, std::vector<Candidate> candidates);
};

std::vector<Candidate> evaluateWebEvidence(const Nomination& nomination,
                                           const std::vector<Candidate>& localCandidates,
                                           const std::vector<WebSearchResult>& searchResults,
                                           const MatchingConfig& config,
                                           std::vector<WebEvidence>* audit = nullptr);

std::vector<WebSearchResult> parseSearxngResponse(std::string_view query,
                                                  std::string_view responseBody,
                                                  std::size_t maxResults);

AnalysisResult finalizeAnalysis(std::vector<Resolution> resolutions,
                                std::string fingerprint, std::string sheetName,
                                std::size_t respondents, std::size_t nominationCells);

}  // namespace gal_year
