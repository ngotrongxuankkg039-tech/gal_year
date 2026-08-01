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

TEST_CASE("web evidence uses authority and independent source consensus") {
  MatchingConfig config;
  config.tavilyThreshold = 0.70;
  config.authoritativeDomains = {"official.example"};
  config.trustedDomains = {"official.example", "trusted-a.example", "trusted-b.example"};

  Nomination nomination;
  nomination.rawText = "游戏A，角色A";
  nomination.normalizedText = normalizeText(nomination.rawText);
  Candidate local;
  local.candidateId = "local-a";
  local.source = "bangumi";
  local.characterExternalId = "c1";
  local.characterName = "角色A";
  local.workExternalId = "w1";
  local.workTitle = "游戏A";
  local.earliestYear = 2018;
  local.score = 0.88;

  auto result = [](std::string domain, std::string snippet, double score = 0.90) {
    return WebSearchResult{"query", "https://" + domain + "/page", "角色A 游戏A",
                           std::move(snippet), score};
  };

  SECTION("authoritative source disambiguates a base candidate and keeps its year") {
    const auto candidates = evaluateWebEvidence(
        nomination, {local}, {result("official.example", "角色A 是游戏A中的角色")}, config);
    REQUIRE(candidates.size() == 1);
    REQUIRE(candidates.front().candidateId == "local-a");
    REQUIRE(candidates.front().earliestYear == 2018);
    REQUIRE(candidates.front().evidenceGrade == EvidenceGrade::Authoritative);
  }

  SECTION("two independent trusted families confirm a base candidate") {
    const auto candidates = evaluateWebEvidence(
        nomination, {local},
        {result("trusted-a.example", "角色A 是游戏A中的角色"),
         result("trusted-b.example", "游戏A 角色介绍：角色A")},
        config);
    REQUIRE(candidates.size() == 1);
    REQUIRE(candidates.front().evidenceGrade == EvidenceGrade::TrustedConsensus);
  }

  SECTION("same family duplicates and a single trusted page do not confirm") {
    const auto candidates = evaluateWebEvidence(
        nomination, {local},
        {result("trusted-a.example", "角色A 是游戏A中的角色"),
         result("sub.trusted-a.example", "游戏A 角色介绍：角色A")},
        config);
    REQUIRE(candidates.empty());
  }

  SECTION("a dynamically detected official page confirms a base candidate on its own") {
    const auto candidates = evaluateWebEvidence(
        nomination, {local},
        {result("new-official.example.net", "Official website: 角色A is a character in 游戏A")}, config);
    REQUIRE(candidates.size() == 1);
    REQUIRE(candidates.front().evidenceGrade == EvidenceGrade::DetectedOfficial);
  }

  SECTION("unrecognized open-web families never confirm") {
    const std::vector<WebSearchResult> two{
        result("source-a.example", "角色A 是游戏A中的角色"),
        result("source-b.example", "角色A is a character in 游戏A")};
    REQUIRE(evaluateWebEvidence(nomination, {local}, two, config).empty());
    auto three = two;
    three.push_back(result("source-c.example", "游戏A character 角色A"));
    const auto candidates = evaluateWebEvidence(nomination, {local}, three, config);
    REQUIRE(candidates.empty());
  }

  SECTION("subdomains are one family and blocked sources never confirm") {
    config.blockedDomains = {"video.example.com"};
    REQUIRE(evaluateWebEvidence(
                nomination, {local},
                {result("a.example.com", "角色A 是游戏A中的角色"),
                 result("b.example.com", "角色A is a character in 游戏A"),
                 result("video.example.com", "游戏A character 角色A")},
                config)
                .empty());
  }


  SECTION("marketing pages are audited but never confirm") {
    std::vector<WebEvidence> audit;
    const auto candidates = evaluateWebEvidence(
        nomination, {local},
        {result("promotion.example", "Official website sponsored discount: 角色A is a character in 游戏A")},
        config, &audit);
    REQUIRE(candidates.empty());
    REQUIRE(audit.size() == 1);
    REQUIRE_FALSE(audit.front().accepted);
  }
  SECTION("low relevance and incomplete fields stay unconfirmed") {
    REQUIRE(evaluateWebEvidence(
                nomination, {local},
                {result("official.example", "角色A 是某个游戏角色", 0.60)}, config)
                .empty());
    REQUIRE(evaluateWebEvidence(
                nomination, {local},
                {WebSearchResult{"query", "https://official.example/page", "角色A",
                                 "角色A 的角色介绍", 0.90}}, config)
                .empty());
  }
}

TEST_CASE("web-only candidates require a complete and consistent release triple") {
  MatchingConfig config;
  config.tavilyThreshold = 0.70;
  config.authoritativeDomains = {"official.example"};
  config.trustedDomains = {"official.example", "trusted-a.example", "trusted-b.example"};
  Nomination nomination;
  nomination.rawText = "游戏A，角色A";
  nomination.normalizedText = normalizeText(nomination.rawText);
  auto result = [](std::string domain, std::string snippet) {
    return WebSearchResult{"query", "https://" + domain + "/page", "角色A 游戏A",
                           std::move(snippet), 0.90};
  };

  SECTION("two sources agreeing on a release year create a supplement") {
    const auto candidates = evaluateWebEvidence(
        nomination, {},
        {result("trusted-a.example", "角色A 登场于游戏A，2018 年发售"),
         result("trusted-b.example", "角色A is a character in 游戏A, released in 2018")},
        config);
    REQUIRE(candidates.size() == 1);
    REQUIRE(candidates.front().source == "web-verified");
    REQUIRE(candidates.front().earliestYear == 2018);
    REQUIRE(candidates.front().evidenceGrade == EvidenceGrade::TrustedConsensus);
  }

  SECTION("one dynamically detected official page with a complete triple creates a supplement") {
    const auto candidates = evaluateWebEvidence(
        nomination, {},
        {result("new-official.example.net",
                "Official website: 角色A is a character in 游戏A, released in 2018")}, config);
    REQUIRE(candidates.size() == 1);
    REQUIRE(candidates.front().source == "web-verified");
    REQUIRE(candidates.front().earliestYear == 2018);
    REQUIRE(candidates.front().evidenceGrade == EvidenceGrade::DetectedOfficial);
  }

  SECTION("a dynamically detected official page without a release year cannot create a supplement") {
    REQUIRE(evaluateWebEvidence(
                nomination, {},
                {result("new-official.example.net",
                        "Official website: 角色A is a character in 游戏A")}, config)
                .empty());
  }

  SECTION("conflicting or unrelated years are rejected") {
    REQUIRE(evaluateWebEvidence(
                nomination, {},
                {result("trusted-a.example", "角色A 登场于游戏A，2018 年发售"),
                 result("trusted-b.example", "角色A 登场于游戏A，2019 年发售")},
                config)
                .empty());
    REQUIRE(evaluateWebEvidence(
                nomination, {},
                {result("official.example", "角色A 游戏A 2018 周年纪念")}, config)
                .empty());
  }

  SECTION("a web-only supplement can be created beside a noisy local candidate") {
    Candidate noisy;
    noisy.candidateId = "wrong-local";
    noisy.source = "bangumi";
    noisy.characterName = "错误角色";
    noisy.workTitle = "错误作品";
    noisy.earliestYear = 2020;
    noisy.score = 0.87;
    const auto candidates = evaluateWebEvidence(
        nomination, {noisy},
        {result("trusted-a.example", "角色A 登场于游戏A，2018 年发售"),
         result("trusted-b.example", "角色A is a character in 游戏A, released in 2018")},
        config);
    REQUIRE(candidates.size() == 1);
    REQUIRE(candidates.front().source == "web-verified");
    REQUIRE(candidates.front().earliestYear == 2018);
  }
}

TEST_CASE("free search is the default and configuration parses explicit modes") {
  MatchingConfig defaults;
  REQUIRE(defaults.webSearchMode == WebSearchMode::Free);
  REQUIRE(defaults.freeMaxQueries == 4);
  REQUIRE(defaults.freeRequestTimeoutSeconds == 12);
  REQUIRE(defaults.webMaxQueries == 6);
  REQUIRE(defaults.webMaxResults == 20);
  REQUIRE(defaults.searxngUrl == "http://127.0.0.1:8080");

  const auto path = std::filesystem::temp_directory_path() / "gal-year-search-mode.json";
  {
    std::ofstream stream(path, std::ios::binary);
    stream << R"({"matching":{"web_search_mode":"hybrid","free_max_queries":3,)"
              R"("free_request_timeout_seconds":9,"web_max_queries":1,)"
              R"("searxng_url":"http://search.local:8888"}})";
  }
  const auto parsed = loadConfig(path);
  std::filesystem::remove(path);
  REQUIRE(parsed.matching.webSearchMode == WebSearchMode::Hybrid);
  REQUIRE(parsed.matching.freeMaxQueries == 3);
  REQUIRE(parsed.matching.freeRequestTimeoutSeconds == 9);
  REQUIRE(parsed.matching.searxngUrl == "http://search.local:8888");
  REQUIRE_THROWS(parseWebSearchMode("paid-by-accident"));
}

TEST_CASE("SearXNG JSON results are bounded and deduplicated") {
  const auto body = R"({
    "results": [
      {"url":"https://official.example/character","title":"角色A - 游戏A","content":"角色A 是游戏A中的角色"},
      {"url":"https://official.example/character","title":"重复结果","content":"duplicate"},
      {"url":"https://trusted.example/page","title":"游戏A 角色 角色A","content":"released in 2018"},
      {"url":"","title":"无地址","content":"ignored"}
    ]
  })";
  const auto results = parseSearxngResponse("角色A 游戏A", body, 2);
  REQUIRE(results.size() == 2);
  REQUIRE(results[0].query == "角色A 游戏A");
  REQUIRE(results[0].url == "https://official.example/character");
  REQUIRE(results[0].score > results[1].score);
  REQUIRE(results[1].url == "https://trusted.example/page");
  REQUIRE_THROWS(parseSearxngResponse("query", R"({"answers":[]})", 10));
}

TEST_CASE("local SearXNG endpoint returns destination pages", "[.network]") {
  HttpClient client("gal-year-test/0.1.0");
  const auto response = client.get(
      "http://127.0.0.1:8080/search?q=Fate%20stay%20night%20Saber&format=json&language=all&"
      "safesearch=0",
      {"Accept: application/json"}, 0);
  const auto results = parseSearxngResponse("Fate stay night Saber", response.body, 10);
  REQUIRE_FALSE(results.empty());
  REQUIRE(results.front().url.starts_with("http"));
  REQUIRE(results.front().url.find("127.0.0.1:8080") == std::string::npos);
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

TEST_CASE("GET fallback is reused after the first Schannel failure") {
  const auto firstRecord = std::filesystem::temp_directory_path() / "gal-year-fake-get-1.txt";
  const auto secondRecord = std::filesystem::temp_directory_path() / "gal-year-fake-get-2.txt";
  std::filesystem::remove(firstRecord);
  std::filesystem::remove(secondRecord);
  ScopedEnvironment curl("GAL_YEAR_CURL", GAL_YEAR_FAKE_CURL_PATH);
  ScopedEnvironment record("GAL_YEAR_FAKE_CURL_RECORD", firstRecord.string());

  HttpClient client("gal-year-test");
  const auto first = client.get("https://127.0.0.1:1/free-source", {"Accept: application/json"}, 0);
  REQUIRE(first.body == R"({"fake_get":true})");
  REQUIRE(readTestFile(firstRecord).find("arg=Accept: application/json") == std::string::npos);
  const auto firstHeader = recordValue(readTestFile(firstRecord), "header_path");
  REQUIRE_FALSE(firstHeader.empty());
  REQUIRE_FALSE(std::filesystem::exists(firstHeader));

  _putenv_s("GAL_YEAR_FAKE_CURL_RECORD", secondRecord.string().c_str());
  const auto second = client.get("https://127.0.0.1:1/next-source", {}, 0);
  REQUIRE(second.body == R"({"fake_get":true})");
  REQUIRE(std::filesystem::exists(secondRecord));
  REQUIRE_FALSE(std::filesystem::exists(recordValue(readTestFile(secondRecord), "header_path")));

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
