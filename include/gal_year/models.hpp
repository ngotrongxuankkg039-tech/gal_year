#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace gal_year {

enum class ResolutionStatus { Confirmed, Ambiguous, Unresolved, Ignored };
enum class EvidenceGrade {
  None,
  SingleTrusted,
  TrustedConsensus,
  DetectedOfficial,
  Authoritative,
};

struct Nomination {
  std::string workbookFingerprint;
  std::string sheetName;
  std::uint32_t row{};
  std::uint32_t column{};
  std::uint32_t slot{};
  std::string submitter;
  std::string rawText;
  std::string normalizedText;
  bool primary{};
};

struct Candidate {
  std::string candidateId;
  std::string source;
  std::string characterExternalId;
  std::string characterName;
  std::string workExternalId;
  std::string workTitle;
  std::optional<int> earliestYear;
  double score{};
  EvidenceGrade evidenceGrade{EvidenceGrade::None};
  std::string evidenceUrl;
  std::string reason;
};

struct WebEvidence {
  std::string normalizedQuery;
  std::string url;
  std::string domain;
  std::string sourceFamily;
  std::string title;
  std::string snippet;
  std::string matchedCharacter;
  std::string matchedWork;
  std::optional<int> extractedYear;
  EvidenceGrade grade{EvidenceGrade::None};
  std::string decisionReason;
  double score{};
  bool accepted{};
};

struct WebSearchResult {
  std::string query;
  std::string url;
  std::string title;
  std::string snippet;
  double score{};
};

struct Resolution {
  Nomination nomination;
  ResolutionStatus status{ResolutionStatus::Unresolved};
  std::optional<Candidate> selected;
  std::vector<Candidate> candidates;
  std::string reason;
  bool duplicateWithinSubmitter{};
};

struct YearSummary {
  int year{};
  std::size_t nominations{};
  std::size_t uniqueCharacters{};
  std::size_t primaryNominations{};
  double confirmationRate{};
};

struct AnalysisResult {
  std::string workbookFingerprint;
  std::string sheetName;
  std::vector<Resolution> resolutions;
  std::vector<YearSummary> years;
  std::size_t respondentCount{};
  std::size_t nominationCellCount{};
  std::size_t confirmedCount{};
  std::size_t duplicateCount{};
};

struct ReviewDecision {
  std::string workbookFingerprint;
  std::string sheetName;
  std::uint32_t row{};
  std::uint32_t column{};
  std::string rawText;
  std::string decision;
  std::string candidateId;
  std::string characterName;
  std::string workTitle;
  std::optional<int> year;
  std::string evidenceUrl;
  std::string saveScope;
};

inline std::string_view toString(ResolutionStatus status) {
  switch (status) {
    case ResolutionStatus::Confirmed: return "confirmed";
    case ResolutionStatus::Ambiguous: return "ambiguous";
    case ResolutionStatus::Unresolved: return "unresolved";
    case ResolutionStatus::Ignored: return "ignored";
  }
  return "unresolved";
}

inline std::string_view toString(EvidenceGrade grade) {
  switch (grade) {
    case EvidenceGrade::None: return "none";
    case EvidenceGrade::SingleTrusted: return "single_trusted";
    case EvidenceGrade::TrustedConsensus: return "trusted_consensus";
    case EvidenceGrade::DetectedOfficial: return "detected_official";
    case EvidenceGrade::Authoritative: return "authoritative";
  }
  return "none";
}

}  // namespace gal_year
