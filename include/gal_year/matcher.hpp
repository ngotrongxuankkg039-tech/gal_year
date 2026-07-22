#pragma once

#include "gal_year/config.hpp"
#include "gal_year/database.hpp"
#include "gal_year/http.hpp"
#include "gal_year/models.hpp"

#include <optional>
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

  std::vector<Candidate> localCandidates(const Nomination& nomination);
  std::vector<Candidate> onlineCandidates(const Nomination& nomination);
  std::vector<Candidate> tavilyEvidence(const Nomination& nomination);
  Resolution choose(const Nomination& nomination, std::vector<Candidate> candidates);
};

AnalysisResult finalizeAnalysis(std::vector<Resolution> resolutions,
                                std::string fingerprint, std::string sheetName,
                                std::size_t respondents, std::size_t nominationCells);

}  // namespace gal_year
