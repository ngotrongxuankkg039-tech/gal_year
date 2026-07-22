#include "gal_year/matcher.hpp"

#include "gal_year/text.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <map>
#include <regex>
#include <set>
#include <unordered_map>

namespace gal_year {
namespace {

std::string domainOf(const std::string& url) {
  static const std::regex pattern(R"(^https?://([^/:?#]+))", std::regex::icase);
  std::smatch match;
  if (!std::regex_search(url, match, pattern)) return {};
  auto domain = match[1].str();
  std::transform(domain.begin(), domain.end(), domain.begin(), [](unsigned char ch) {
    return static_cast<char>(std::tolower(ch));
  });
  if (domain.starts_with("www.")) domain.erase(0, 4);
  return domain;
}

bool trustedDomain(const std::string& domain, const MatchingConfig& config) {
  return std::any_of(config.trustedDomains.begin(), config.trustedDomains.end(),
                     [&](const std::string& allowed) {
                       return domain == allowed ||
                              (domain.size() > allowed.size() &&
                               domain.ends_with("." + allowed));
                     });
}

std::optional<int> extractYear(const std::string& text) {
  static const std::regex yearPattern(R"((?:^|[^0-9])((?:19|20)[0-9]{2})(?:[^0-9]|$))");
  std::smatch match;
  if (!std::regex_search(text, match, yearPattern)) return std::nullopt;
  const int year = std::stoi(match[1].str());
  if (year < 1980 || year > 2100) return std::nullopt;
  return year;
}

void deduplicateCandidates(std::vector<Candidate>& values) {
  std::unordered_map<std::string, std::size_t> positions;
  std::vector<Candidate> deduped;
  for (auto& value : values) {
    if (value.candidateId.empty()) {
      value.candidateId = makeCandidateId(value.source, value.characterExternalId,
                                          value.workExternalId);
    }
    const auto found = positions.find(value.candidateId);
    if (found == positions.end()) {
      positions[value.candidateId] = deduped.size();
      deduped.push_back(std::move(value));
    } else if (value.score > deduped[found->second].score) {
      deduped[found->second] = std::move(value);
    }
  }
  values = std::move(deduped);
}

}  // namespace

Matcher::Matcher(Database* database, const AppConfig& config)
    : database_(database), config_(config) {
  if (config.matching.enableOnlineFallback || !config.tavilyApiKey.empty()) {
    http_.emplace(config.bangumiUserAgent);
  }
}

std::vector<Candidate> Matcher::localCandidates(const Nomination& nomination) {
  std::vector<Candidate> result;
  if (!database_ || !database_->available()) return result;

  if (auto row = database_->rowOverride(nomination)) {
    result.push_back(std::move(*row));
    return result;
  }

  auto global = database_->globalAliasCandidates(nomination.normalizedText);
  result.insert(result.end(), std::make_move_iterator(global.begin()),
                std::make_move_iterator(global.end()));

  auto supplements = database_->supplementalCandidates(nomination.normalizedText);
  result.insert(result.end(), std::make_move_iterator(supplements.begin()),
                std::make_move_iterator(supplements.end()));

  auto whole = database_->findCandidates(nomination.normalizedText, std::nullopt);
  result.insert(result.end(), std::make_move_iterator(whole.begin()),
                std::make_move_iterator(whole.end()));

  for (const auto& [character, work] : candidateSplits(nomination.rawText)) {
    auto split = database_->findCandidates(normalizeText(character), normalizeText(work));
    result.insert(result.end(), std::make_move_iterator(split.begin()),
                  std::make_move_iterator(split.end()));
  }
  deduplicateCandidates(result);
  return result;
}

std::vector<Candidate> Matcher::onlineCandidates(const Nomination& nomination) {
  std::vector<Candidate> candidates;
  if (!http_ || !config_.matching.enableOnlineFallback) return candidates;

  std::vector<std::pair<std::string, std::string>> queries = candidateSplits(nomination.rawText);
  if (queries.empty()) queries.emplace_back(displayClean(nomination.rawText), std::string{});
  std::set<std::pair<std::string, std::string>> uniqueQueries;
  std::size_t attempts = 0;
  for (const auto& [characterHint, workHint] : queries) {
    const auto key = std::pair{normalizeText(characterHint), normalizeText(workHint)};
    if (key.first.empty() || !uniqueQueries.insert(key).second) continue;
    if (++attempts > 8) break;
    try {
      nlohmann::json request{
          {"filters", nlohmann::json::array({"search", "=", characterHint})},
          {"fields", "id,name,original,aliases,vns{id,title,alttitle,aliases,released,release{released}}"},
          {"results", 10},
      };
      const auto response = http_->postJson("https://api.vndb.org/kana/character",
                                            request.dump(), {}, 1);
      const auto body = nlohmann::json::parse(response.body);
      for (const auto& item : body.value("results", nlohmann::json::array())) {
        std::vector<std::string> characterNames;
        characterNames.push_back(item.value("name", ""));
        if (item.contains("original") && item["original"].is_string()) {
          characterNames.push_back(item["original"].get<std::string>());
        }
        for (const auto& alias : item.value("aliases", nlohmann::json::array())) {
          if (alias.is_string()) characterNames.push_back(alias.get<std::string>());
        }
        const bool characterExact = std::any_of(
            characterNames.begin(), characterNames.end(),
            [&](const std::string& value) { return normalizeText(value) == key.first; });

        bool relationMatched = key.second.empty();
        std::optional<int> earliestYear;
        std::string earliestWorkId;
        std::string earliestWorkTitle;
        for (const auto& vn : item.value("vns", nlohmann::json::array())) {
          std::vector<std::string> workNames{vn.value("title", "")};
          if (vn.contains("alttitle") && vn["alttitle"].is_string()) {
            workNames.push_back(vn["alttitle"].get<std::string>());
          }
          for (const auto& alias : vn.value("aliases", nlohmann::json::array())) {
            if (alias.is_string()) workNames.push_back(alias.get<std::string>());
          }
          if (!key.second.empty() && std::any_of(workNames.begin(), workNames.end(),
              [&](const std::string& value) {
                const auto normalized = normalizeText(value);
                return !normalized.empty() &&
                       (normalized == key.second ||
                        normalized.find(key.second) != std::string::npos ||
                        key.second.find(normalized) != std::string::npos);
              })) {
            relationMatched = true;
          }
          std::optional<int> year;
          if (vn.contains("release") && vn["release"].is_object()) {
            const auto released = vn["release"].value("released", "");
            if (released.size() >= 4 && std::isdigit(static_cast<unsigned char>(released[0]))) {
              year = std::stoi(released.substr(0, 4));
            }
          }
          if (!year) {
            const auto released = vn.value("released", "");
            if (released.size() >= 4 && std::isdigit(static_cast<unsigned char>(released[0]))) {
              year = std::stoi(released.substr(0, 4));
            }
          }
          if (year && (!earliestYear || *year < *earliestYear)) {
            earliestYear = year;
            earliestWorkId = vn.value("id", "");
            earliestWorkTitle = vn.value("title", "");
          }
        }
        if (!relationMatched || !earliestYear || earliestWorkTitle.empty()) continue;
        Candidate candidate;
        candidate.source = "vndb-live";
        candidate.characterExternalId = item.value("id", "");
        candidate.characterName = item.value("name", "");
        candidate.workExternalId = earliestWorkId;
        candidate.workTitle = earliestWorkTitle;
        candidate.earliestYear = earliestYear;
        candidate.score = key.second.empty() ? 0.86 : (characterExact ? 0.96 : 0.91);
        candidate.evidenceUrl = "https://vndb.org/" + candidate.characterExternalId;
        candidate.reason = key.second.empty()
                               ? "VNDB 在线角色搜索，缺少作品消歧"
                               : "VNDB 在线角色—作品关系验证，并采用最早关联发行年份";
        candidate.candidateId = makeCandidateId(candidate.source, candidate.characterExternalId,
                                                candidate.workExternalId);
        candidates.push_back(std::move(candidate));
      }
    } catch (...) {
      // 单次在线查询失败不应中断整份工作簿；继续其他拆分或转入 Tavily/人工复核。
    }
  }
  deduplicateCandidates(candidates);
  return candidates;
}

std::vector<Candidate> Matcher::tavilyEvidence(const Nomination& nomination) {
  std::vector<Candidate> candidates;
  if (!http_ || config_.tavilyApiKey.empty()) return candidates;

  nlohmann::json request{
      {"query", nomination.rawText + " 角色 作品 发售日"},
      {"search_depth", "basic"},
      {"max_results", 5},
      {"include_answer", false},
      {"include_raw_content", false},
  };
  if (!config_.matching.trustedDomains.empty()) {
    request["include_domains"] = config_.matching.trustedDomains;
  }
  const auto response = http_->postJson(
      "https://api.tavily.com/search", request.dump(),
      {"Authorization: Bearer " + config_.tavilyApiKey});
  const auto body = nlohmann::json::parse(response.body);

  struct Evidence {
    std::string url;
    std::string domain;
    std::string title;
    std::string text;
    std::optional<int> year;
    double score{};
  };
  std::vector<Evidence> evidence;
  for (const auto& item : body.value("results", nlohmann::json::array())) {
    const auto score = item.value("score", 0.0);
    const auto url = item.value("url", "");
    const auto domain = domainOf(url);
    if (score < config_.matching.tavilyThreshold || !trustedDomain(domain, config_.matching)) {
      continue;
    }
    const auto title = item.value("title", "");
    const auto content = item.value("content", "");
    evidence.push_back({url, domain, title, title + " " + content,
                        extractYear(title + " " + content), score});
  }

  const auto splits = candidateSplits(nomination.rawText);
  const std::string character = splits.empty() ? displayClean(nomination.rawText) : splits.front().first;
  const std::string work = splits.empty() ? std::string{} : splits.front().second;

  std::map<int, std::vector<Evidence>> byYear;
  for (const auto& item : evidence) {
    const auto normalizedEvidence = normalizeText(item.text);
    const bool mentionsTriple = !work.empty() &&
                                normalizedEvidence.find(normalizeText(character)) != std::string::npos &&
                                normalizedEvidence.find(normalizeText(work)) != std::string::npos;
    if (item.year && mentionsTriple) byYear[*item.year].push_back(item);
    Candidate single;
    single.source = "web";
    single.characterExternalId = sha256Text(normalizeText(character)).substr(0, 16);
    single.characterName = character;
    single.workExternalId = sha256Text(normalizeText(work.empty() ? item.title : work)).substr(0, 16);
    single.workTitle = work.empty() ? item.title : work;
    single.earliestYear = item.year;
    single.score = std::min(0.79, item.score);
    single.evidenceUrl = item.url;
    single.reason = "单一网页证据，只能进入人工复核";
    single.candidateId = makeCandidateId(single.source, single.characterExternalId,
                                         single.workExternalId);
    candidates.push_back(std::move(single));
  }

  for (const auto& [year, items] : byYear) {
    std::set<std::string> domains;
    for (const auto& item : items) domains.insert(item.domain);
    if (domains.size() < 2 || character.empty() || work.empty()) continue;
    Candidate aggregate;
    aggregate.source = "web-verified";
    aggregate.characterExternalId = sha256Text(normalizeText(character)).substr(0, 16);
    aggregate.characterName = character;
    aggregate.workExternalId = sha256Text(normalizeText(work)).substr(0, 16);
    aggregate.workTitle = work;
    aggregate.earliestYear = year;
    aggregate.score = 0.91;
    for (const auto& item : items) {
      if (!aggregate.evidenceUrl.empty()) aggregate.evidenceUrl += "\n";
      aggregate.evidenceUrl += item.url;
    }
    aggregate.reason = "两个独立可信域名给出一致的完整三元组";
    aggregate.candidateId = makeCandidateId(aggregate.source, aggregate.characterExternalId,
                                            aggregate.workExternalId);
    candidates.push_back(std::move(aggregate));
  }
  deduplicateCandidates(candidates);
  return candidates;
}

Resolution Matcher::choose(const Nomination& nomination, std::vector<Candidate> candidates) {
  Resolution result;
  result.nomination = nomination;
  if (candidates.size() == 1 && candidates.front().source == "ignored") {
    result.status = ResolutionStatus::Ignored;
    result.reason = candidates.front().reason;
    return result;
  }
  std::sort(candidates.begin(), candidates.end(), [](const Candidate& left, const Candidate& right) {
    if (left.score != right.score) return left.score > right.score;
    return left.candidateId < right.candidateId;
  });
  result.candidates = std::move(candidates);
  if (result.candidates.empty()) {
    result.status = ResolutionStatus::Unresolved;
    result.reason = "本地数据库与可信搜索均无候选";
    return result;
  }

  const auto& best = result.candidates.front();
  const bool enoughGap = result.candidates.size() == 1 ||
                         best.score - result.candidates[1].score >= config_.matching.minimumGap;
  if (best.score >= config_.matching.confirmThreshold && enoughGap && best.earliestYear &&
      !best.characterName.empty() && !best.workTitle.empty()) {
    result.status = ResolutionStatus::Confirmed;
    result.selected = best;
    result.reason = best.reason;
  } else {
    result.status = ResolutionStatus::Ambiguous;
    result.reason = !best.earliestYear ? "最高分候选缺少可信发行年份"
                                      : "候选分数或领先差距不足，需要人工确认";
  }
  return result;
}

Resolution Matcher::resolve(const Nomination& nomination) {
  auto candidates = localCandidates(nomination);
  if (candidates.empty() && config_.matching.enableOnlineFallback) {
    auto online = onlineCandidates(nomination);
    candidates.insert(candidates.end(), std::make_move_iterator(online.begin()),
                      std::make_move_iterator(online.end()));
  }
  const bool needsSearchEvidence = candidates.empty() || std::none_of(
      candidates.begin(), candidates.end(), [&](const Candidate& candidate) {
        return candidate.score >= config_.matching.confirmThreshold && candidate.earliestYear;
      });
  if (needsSearchEvidence && http_ && !config_.tavilyApiKey.empty()) {
    auto web = tavilyEvidence(nomination);
    candidates.insert(candidates.end(), std::make_move_iterator(web.begin()),
                      std::make_move_iterator(web.end()));
  }
  auto result = choose(nomination, std::move(candidates));
  if (database_ && database_->available() && result.status == ResolutionStatus::Confirmed &&
      result.selected && (result.selected->source == "vndb-live" ||
                          result.selected->source == "web-verified")) {
    try {
      database_->saveSupplement(nomination.normalizedText, *result.selected);
    } catch (...) {
      // 补充缓存失败不改变本次已经有完整证据的解析结果。
    }
  }
  return result;
}

AnalysisResult finalizeAnalysis(std::vector<Resolution> resolutions,
                                std::string fingerprint, std::string sheetName,
                                std::size_t respondents, std::size_t nominationCells) {
  AnalysisResult result;
  result.workbookFingerprint = std::move(fingerprint);
  result.sheetName = std::move(sheetName);
  result.respondentCount = respondents;
  result.nominationCellCount = nominationCells;

  std::map<std::string, std::size_t> firstBySubmitterAndCharacter;
  for (std::size_t index = 0; index < resolutions.size(); ++index) {
    auto& current = resolutions[index];
    if (current.status != ResolutionStatus::Confirmed || !current.selected) continue;
    const auto key = normalizeText(current.nomination.submitter) + "\n" +
                     normalizeText(current.selected->characterName);
    const auto [found, inserted] = firstBySubmitterAndCharacter.emplace(key, index);
    if (!inserted) {
      current.duplicateWithinSubmitter = true;
      ++result.duplicateCount;
      if (current.nomination.primary) resolutions[found->second].nomination.primary = true;
    }
  }

  struct Accumulator {
    std::size_t nominations{};
    std::size_t primary{};
    std::set<std::string> characters;
  };
  std::map<int, Accumulator> byYear;
  for (const auto& current : resolutions) {
    if (current.status != ResolutionStatus::Confirmed || !current.selected ||
        !current.selected->earliestYear || current.duplicateWithinSubmitter) {
      continue;
    }
    ++result.confirmedCount;
    auto& year = byYear[*current.selected->earliestYear];
    ++year.nominations;
    if (current.nomination.primary) ++year.primary;
    year.characters.insert(normalizeText(current.selected->characterName));
  }
  const double confirmationRate = nominationCells == 0
                                      ? 0.0
                                      : static_cast<double>(result.confirmedCount) /
                                            static_cast<double>(nominationCells);
  for (const auto& [year, accumulator] : byYear) {
    result.years.push_back({year, accumulator.nominations, accumulator.characters.size(),
                            accumulator.primary, confirmationRate});
  }
  result.resolutions = std::move(resolutions);
  return result;
}

}  // namespace gal_year
