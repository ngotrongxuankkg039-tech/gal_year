#pragma once

#include "gal_year/models.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace gal_year {

struct ImportedNominations {
  std::string fingerprint;
  std::string sheetName;
  std::size_t respondentCount{};
  std::vector<Nomination> nominations;
};

ImportedNominations importNominations(const std::filesystem::path& input,
                                      const std::optional<std::string>& requestedSheet);
ImportedNominations importEmbeddedNominations(const std::filesystem::path& reviewWorkbook);
void exportAnalysis(const AnalysisResult& result, const std::filesystem::path& output);
std::vector<ReviewDecision> importReviewWorkbook(const std::filesystem::path& input);

}  // namespace gal_year
