#include "gal_year/matcher.hpp"
#include "gal_year/http.hpp"
#include "gal_year/text.hpp"
#include "gal_year/xlsx.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>

using namespace gal_year;

#ifdef _WIN32
namespace {

std::string readTestFile(const std::filesystem::path& path) {
  std::ifstream stream(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
}

std::string recordValue(const std::string& record, const std::string& key) {
  const auto begin = record.find(key + "=");
  if (begin == std::string::npos) return {};
  const auto valueBegin = begin + key.size() + 1;
  const auto end = record.find('\n', valueBegin);
  return record.substr(valueBegin, end == std::string::npos ? end : end - valueBegin);
}

class ScopedEnvironment {
 public:
  ScopedEnvironment(std::string name, std::string value) : name_(std::move(name)) {
    if (const char* previous = std::getenv(name_.c_str())) previous_ = previous;
    _putenv_s(name_.c_str(), value.c_str());
  }
  ~ScopedEnvironment() { _putenv_s(name_.c_str(), previous_.c_str()); }

 private:
  std::string name_;
  std::string previous_;
};

}  // namespace
#endif

TEST_CASE("Unicode normalization and candidate splitting") {
  REQUIRE(normalizeText("  ＡＢＣ， 角色  ") == "abc 角色");
  const auto splits = candidateSplits("千恋＊万花，丛雨");
  REQUIRE(std::find(splits.begin(), splits.end(), std::pair<std::string, std::string>{"千恋*万花", "丛雨"}) != splits.end());
  REQUIRE(std::find(splits.begin(), splits.end(), std::pair<std::string, std::string>{"丛雨", "千恋*万花"}) != splits.end());
  REQUIRE(sha256Text("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
}

#ifdef _WIN32
TEST_CASE("JSON POST fallback keeps secrets out of command line and cleans temporary files") {
  const auto firstRecord = std::filesystem::temp_directory_path() / "gal-year-fake-curl-1.txt";
  const auto secondRecord = std::filesystem::temp_directory_path() / "gal-year-fake-curl-2.txt";
  std::filesystem::remove(firstRecord);
  std::filesystem::remove(secondRecord);
  ScopedEnvironment curl("GAL_YEAR_CURL", GAL_YEAR_FAKE_CURL_PATH);
  ScopedEnvironment record("GAL_YEAR_FAKE_CURL_RECORD", firstRecord.string());

  HttpClient client("gal-year-test");
  const auto first = client.postJson(
      "https://127.0.0.1:1/test", R"({"query":"private-body"})",
      {"Authorization: Bearer test-secret"}, 0);
  REQUIRE(first.status == 200);
  REQUIRE(first.body == R"({"fake":true})");

  const auto firstText = readTestFile(firstRecord);
  REQUIRE(firstText.find("test-secret") == std::string::npos);
  REQUIRE(firstText.find("private-body") == std::string::npos);
  const auto firstHeader = recordValue(firstText, "header_path");
  const auto firstBody = recordValue(firstText, "body_path");
  const auto firstOutput = recordValue(firstText, "output_path");
  const auto firstResponseHeader = recordValue(firstText, "response_header_path");
  REQUIRE_FALSE(std::filesystem::exists(firstHeader));
  REQUIRE_FALSE(std::filesystem::exists(firstBody));
  REQUIRE_FALSE(std::filesystem::exists(firstOutput));
  REQUIRE_FALSE(std::filesystem::exists(firstResponseHeader));

  _putenv_s("GAL_YEAR_FAKE_CURL_RECORD", secondRecord.string().c_str());
  const auto second = client.postJson(
      "https://127.0.0.1:1/test", R"({"query":"private-body"})",
      {"Authorization: Bearer test-secret"}, 0);
  REQUIRE(second.body == R"({"fake":true})");
  const auto secondText = readTestFile(secondRecord);
  REQUIRE(recordValue(firstText, "header_path") != recordValue(secondText, "header_path"));
  REQUIRE_FALSE(std::filesystem::exists(recordValue(secondText, "header_path")));
  REQUIRE_FALSE(std::filesystem::exists(recordValue(secondText, "body_path")));
  REQUIRE_FALSE(std::filesystem::exists(recordValue(secondText, "output_path")));
  REQUIRE_FALSE(std::filesystem::exists(recordValue(secondText, "response_header_path")));

  REQUIRE_THROWS_AS(client.postJson("https://127.0.0.1:1/test", "{}",
                                    {"X-Test: safe\r\nInjected: value"}, 0),
                    std::invalid_argument);
  std::filesystem::remove(firstRecord);
  std::filesystem::remove(secondRecord);
}
#endif

TEST_CASE("VNDB POST and Bangumi GET online fallback probe", "[.network]") {
  HttpClient client("gal-year-test/0.1.0");
  const auto bangumi = client.get(
      "https://raw.githubusercontent.com/bangumi/Archive/master/aux/latest.json", {}, 0);
  REQUIRE(bangumi.status == 200);
  REQUIRE(bangumi.body.find("browser_download_url") != std::string::npos);

  const auto response = client.postJson(
      "https://api.vndb.org/kana/vn",
      R"({"filters":["id","=","v17"],"fields":"title","results":1})", {}, 0);
  REQUIRE(response.status == 200);
  REQUIRE(response.body.find("\"results\"") != std::string::npos);
  REQUIRE(response.body.find("\"v17\"") != std::string::npos);

  const auto page = client.postJson(
      "https://api.vndb.org/kana/vn",
      R"({"filters":[],"sort":"id","results":100,"page":1,"fields":"id,title,alttitle,aliases,released"})",
      {}, 0);
  REQUIRE(page.status == 200);
  REQUIRE(page.body.find("\"more\":true") != std::string::npos);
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
