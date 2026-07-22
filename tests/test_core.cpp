#include "gal_year/matcher.hpp"
#include "gal_year/text.hpp"
#include "gal_year/xlsx.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <filesystem>

using namespace gal_year;

TEST_CASE("Unicode normalization and candidate splitting") {
  REQUIRE(normalizeText("  ＡＢＣ， 角色  ") == "abc 角色");
  const auto splits = candidateSplits("千恋＊万花，丛雨");
  REQUIRE(std::find(splits.begin(), splits.end(), std::pair<std::string, std::string>{"千恋*万花", "丛雨"}) != splits.end());
  REQUIRE(std::find(splits.begin(), splits.end(), std::pair<std::string, std::string>{"丛雨", "千恋*万花"}) != splits.end());
  REQUIRE(sha256Text("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
}

TEST_CASE("same submitter and canonical character counts once") {
  auto nomination = [](std::string submitter, bool primary, std::uint32_t column) {
    Nomination item;
    item.submitter = std::move(submitter);
    item.primary = primary;
    item.column = column;
    item.rawText = "角色A";
    item.normalizedText = "角色a";
    return item;
  };
  auto confirmed = [](Nomination item) {
    Resolution resolution;
    resolution.nomination = std::move(item);
    resolution.status = ResolutionStatus::Confirmed;
    Candidate candidate;
    candidate.characterName = "角色A";
    candidate.workTitle = "游戏A";
    candidate.earliestYear = 2018;
    resolution.selected = candidate;
    return resolution;
  };
  std::vector<Resolution> input;
  input.push_back(confirmed(nomination("甲", false, 3)));
  input.push_back(confirmed(nomination("甲", true, 2)));
  input.push_back(confirmed(nomination("乙", false, 3)));
  const auto result = finalizeAnalysis(std::move(input), "hash", "sheet", 2, 3);
  REQUIRE(result.confirmedCount == 2);
  REQUIRE(result.duplicateCount == 1);
  REQUIRE(result.years.size() == 1);
  REQUIRE(result.years[0].nominations == 2);
  REQUIRE(result.years[0].uniqueCharacters == 1);
  REQUIRE(result.years[0].primaryNominations == 1);
}

TEST_CASE("provided collection workbook imports expected business cells") {
  const std::filesystem::path sample = L"C:/Users/xuyug/Documents/南北林联合萌战提名（收集结果）.xlsx";
  if (!std::filesystem::exists(sample)) {
    SUCCEED("sample workbook is optional on other machines");
    return;
  }
  const auto imported = importNominations(sample, std::nullopt);
  REQUIRE(imported.respondentCount == 69);
  REQUIRE(imported.nominations.size() == 337);
  REQUIRE(std::all_of(imported.nominations.begin(), imported.nominations.end(),
                      [](const Nomination& item) { return item.column >= 2 && item.column <= 8; }));
}

TEST_CASE("analysis workbook round trips embedded nominations and review sheet") {
  Nomination nomination;
  nomination.workbookFingerprint = std::string(64, 'a');
  nomination.sheetName = "收集结果";
  nomination.row = 2;
  nomination.column = 2;
  nomination.slot = 1;
  nomination.submitter = "测试者";
  nomination.rawText = "作品A，角色A";
  nomination.normalizedText = normalizeText(nomination.rawText);
  nomination.primary = true;
  Resolution unresolved;
  unresolved.nomination = nomination;
  unresolved.status = ResolutionStatus::Unresolved;
  unresolved.reason = "测试待确认";
  auto result = finalizeAnalysis({unresolved}, nomination.workbookFingerprint,
                                 nomination.sheetName, 1, 1);
  const auto output = std::filesystem::temp_directory_path() / "gal-year-roundtrip-结果.xlsx";
  exportAnalysis(result, output);
  const auto decisions = importReviewWorkbook(output);
  const auto embedded = importEmbeddedNominations(output);
  REQUIRE(decisions.empty());
  REQUIRE(embedded.respondentCount == 1);
  REQUIRE(embedded.nominations.size() == 1);
  REQUIRE(embedded.nominations.front().rawText == nomination.rawText);
  std::filesystem::remove(output);
}
