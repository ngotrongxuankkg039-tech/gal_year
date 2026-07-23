#include "gal_year/matcher.hpp"

#include "gal_year/text.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <iostream>
#include <map>
#include <regex>
#include <set>
#include <unordered_map>
#include <unordered_set>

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

bool listedDomain(const std::string& domain, const std::vector<std::string>& values) {
  return std::any_of(values.begin(), values.end(), [&](const std::string& allowed) {
    return domain == allowed ||
           (domain.size() > allowed.size() && domain.ends_with("." + allowed));
  });
}

enum class DomainTrust { Untrusted, Trusted, Authoritative };

DomainTrust domainTrust(const std::string& domain, const MatchingConfig& config) {
  if (listedDomain(domain, config.authoritativeDomains)) return DomainTrust::Authoritative;
  return trustedDomain(domain, config) ? DomainTrust::Trusted : DomainTrust::Untrusted;
}

std::optional<int> extractReleaseYear(const std::string& text) {
  static const std::vector<std::regex> patterns{
      std::regex(R"((?:release(?:d| date)?|launch(?:ed)?|发售|发行|発売|配信開始)[^0-9]{0,40}((?:19|20)[0-9]{2}))",
                 std::regex::icase),
      std::regex(R"(((?:19|20)[0-9]{2})[^\n]{0,40}(?:release(?:d| date)?|launch(?:ed)?|发售|发行|発売|配信開始))",
                 std::regex::icase)};
  std::set<int> years;
  for (const auto& pattern : patterns) {
    for (std::sregex_iterator it(text.begin(), text.end(), pattern), end; it != end; ++it) {
      const int year = std::stoi((*it)[1].str());
      if (year >= 1980 && year <= 2100) years.insert(year);
    }
  }
  if (years.size() != 1) return std::nullopt;
  return *years.begin();
}

std::string sourceFamily(const std::string& domain, const MatchingConfig& config) {
  if (listedDomain(domain, {"bangumi.tv", "bgm.tv"})) return "bangumi";
  if (listedDomain(domain, {"vndb.org"})) return "vndb";
  for (const auto& root : config.authoritativeDomains) {
    if (listedDomain(domain, {root})) return root;
  }
  for (const auto& root : config.trustedDomains) {
    if (listedDomain(domain, {root})) return root;
  }
  return domain;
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

std::string truncateForStorage(std::string value, std::size_t limit) {
  if (value.size() <= limit) return value;
  value.resize(limit);
  return value;
}

bool containsNormalized(const std::string& haystack, const std::string& needle) {
  return !needle.empty() && haystack.find(needle) != std::string::npos;
}

bool containsExplicitRelation(const std::string& text, const std::string& character,
                              const std::string& work) {
  if (!containsNormalized(text, character) || !containsNormalized(text, work)) return false;
  const std::vector<std::string> patterns{
      character + " 登场于" + work,
      character + " 登場於" + work,
      character + " appears in " + work,
      character + " is a character in " + work,
      work + " 角色 " + character,
      work + " character " + character,
  };
  return std::any_of(patterns.begin(), patterns.end(), [&](const std::string& pattern) {
    return text.find(pattern) != std::string::npos;
  });
}

void appendEvidenceUrl(std::string& target, const std::string& url) {
  if (url.empty() || target.find(url) != std::string::npos) return;
  if (!target.empty()) target += "\n";
  target += url;
}

}  // namespace

std::vector<Candidate> evaluateWebEvidence(const Nomination& nomination,
                                           const std::vector<Candidate>& localCandidates,
                                           const std::vector<WebSearchResult>& searchResults,
                                           const MatchingConfig& config,
                                           std::vector<WebEvidence>* audit) {
  struct Prepared {
    WebEvidence evidence;
    std::string normalizedText;
    DomainTrust trust{DomainTrust::Untrusted};
  };
  std::vector<Prepared> prepared;
  prepared.reserve(searchResults.size());
  for (const auto& item : searchResults) {
    Prepared value;
    value.evidence.normalizedQuery = normalizeText(item.query);
    value.evidence.url = truncateForStorage(item.url, 2048);
    value.evidence.domain = truncateForStorage(domainOf(item.url), 255);
    value.evidence.sourceFamily =
        truncateForStorage(sourceFamily(value.evidence.domain, config), 255);
    value.evidence.title = truncateForStorage(item.title, 1024);
    value.evidence.snippet = item.snippet;
    value.evidence.score = item.score;
    value.normalizedText = normalizeText(item.title + " " + item.snippet);
    value.evidence.extractedYear = extractReleaseYear(item.title + " " + item.snippet);
    value.trust = domainTrust(value.evidence.domain, config);
    value.evidence.grade = value.trust == DomainTrust::Authoritative
                                ? EvidenceGrade::Authoritative
                                : (value.trust == DomainTrust::Trusted
                                       ? EvidenceGrade::SingleTrusted
                                       : EvidenceGrade::None);
    if (item.score < config.tavilyThreshold) {
      value.evidence.decisionReason = "搜索相关度低于阈值";
    } else if (value.trust == DomainTrust::Untrusted) {
      value.evidence.decisionReason = "非配置可信域名，仅保留审计";
    }
    prepared.push_back(std::move(value));
  }

  std::vector<Candidate> candidates;
  std::vector<bool> matched(prepared.size());
  for (const auto& local : localCandidates) {
    const auto character = normalizeText(local.characterName);
    const auto work = normalizeText(local.workTitle);
    if (character.empty() || work.empty()) continue;
    std::set<std::string> trustedFamilies;
    bool authoritative = false;
    std::vector<std::size_t> supporting;
    for (std::size_t index = 0; index < prepared.size(); ++index) {
      auto& item = prepared[index];
      if (item.evidence.score < config.tavilyThreshold ||
          item.trust == DomainTrust::Untrusted ||
          !containsNormalized(item.normalizedText, character) ||
          !containsNormalized(item.normalizedText, work)) {
        continue;
      }
      matched[index] = true;
      supporting.push_back(index);
      trustedFamilies.insert(item.evidence.sourceFamily);
      authoritative = authoritative || item.trust == DomainTrust::Authoritative;
      item.evidence.matchedCharacter = local.characterName;
      item.evidence.matchedWork = local.workTitle;
      item.evidence.accepted = true;
      item.evidence.decisionReason = "网页同时包含基础库候选的角色与作品";
    }
    const bool consensus = trustedFamilies.size() >= 2;
    if (!authoritative && !consensus) continue;
    Candidate verified = local;
    verified.evidenceGrade = authoritative ? EvidenceGrade::Authoritative
                                           : EvidenceGrade::TrustedConsensus;
    verified.score = authoritative ? 0.96 : 0.94;
    verified.reason = authoritative
                          ? "权威网页确认基础库角色—作品关系；年份沿用基础库最早记录"
                          : "两个独立可信来源确认基础库角色—作品关系；年份沿用基础库最早记录";
    for (const auto index : supporting) {
      appendEvidenceUrl(verified.evidenceUrl, prepared[index].evidence.url);
      if (consensus && !authoritative) {
        prepared[index].evidence.grade = EvidenceGrade::TrustedConsensus;
      }
    }
    candidates.push_back(std::move(verified));
  }

  if (localCandidates.empty()) {
    const auto splits = candidateSplits(nomination.rawText);
    for (const auto& [characterName, workTitle] : splits) {
      const auto character = normalizeText(characterName);
      const auto work = normalizeText(workTitle);
      if (character.empty() || work.empty()) continue;
      std::map<int, std::vector<std::size_t>> byYear;
      for (std::size_t index = 0; index < prepared.size(); ++index) {
        auto& item = prepared[index];
        if (item.evidence.score < config.tavilyThreshold ||
            item.trust == DomainTrust::Untrusted || !item.evidence.extractedYear ||
            !containsExplicitRelation(item.normalizedText, character, work)) {
          continue;
        }
        matched[index] = true;
        item.evidence.matchedCharacter = characterName;
        item.evidence.matchedWork = workTitle;
        byYear[*item.evidence.extractedYear].push_back(index);
      }
      if (byYear.size() != 1) continue;
      const auto& [year, indexes] = *byYear.begin();
      std::set<std::string> families;
      bool authoritative = false;
      for (const auto index : indexes) {
        families.insert(prepared[index].evidence.sourceFamily);
        authoritative = authoritative ||
                        prepared[index].trust == DomainTrust::Authoritative;
      }
      if (!authoritative && families.size() < 2) continue;
      Candidate verified;
      verified.source = "web-verified";
      verified.characterExternalId = sha256Text(character).substr(0, 16);
      verified.characterName = displayClean(characterName);
      verified.workExternalId = sha256Text(work).substr(0, 16);
      verified.workTitle = displayClean(workTitle);
      verified.earliestYear = year;
      verified.score = authoritative ? 0.96 : 0.94;
      verified.evidenceGrade = authoritative ? EvidenceGrade::Authoritative
                                             : EvidenceGrade::TrustedConsensus;
      verified.reason = authoritative
                            ? "权威网页包含完整角色—作品—原始发行年份证据"
                            : "两个独立可信来源给出一致的角色—作品—原始发行年份";
      for (const auto index : indexes) {
        auto& item = prepared[index].evidence;
        item.accepted = true;
        item.grade = verified.evidenceGrade;
        item.decisionReason = verified.reason;
        appendEvidenceUrl(verified.evidenceUrl, item.url);
      }
      verified.candidateId = makeCandidateId(verified.source, verified.characterExternalId,
                                              verified.workExternalId);
      candidates.push_back(std::move(verified));
    }
  }

  if (audit) {
    for (std::size_t index = 0; index < prepared.size(); ++index) {
      auto& item = prepared[index].evidence;
      if (item.decisionReason.empty()) {
        item.decisionReason = matched[index] ? "证据不足以形成权威单源或可信双源"
                                             : "未同时匹配角色与作品";
      }
      audit->push_back(std::move(item));
    }
  }
  deduplicateCandidates(candidates);
  return candidates;
}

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

std::vector<Candidate> Matcher::tavilyEvidence(
    const Nomination& nomination, const std::vector<Candidate>& localCandidates) {
  if (!http_ || config_.tavilyApiKey.empty() || config_.matching.webMaxQueries == 0) return {};

  struct Query {
    std::string text;
    std::string depth;
    unsigned maxResults{};
  };
  std::vector<Query> queries;
  std::set<std::string> seenQueries;
  auto addQuery = [&](std::string text, std::string depth, unsigned maxResults) {
    if (queries.size() >= config_.matching.webMaxQueries) return;
    text = displayClean(text);
    const auto normalized = normalizeText(text);
    if (normalized.empty() || !seenQueries.insert(normalized).second) return;
    queries.push_back({std::move(text), std::move(depth),
                       std::min(maxResults, config_.matching.webMaxResults)});
  };

  const auto raw = displayClean(nomination.rawText);
  addQuery(raw + " 角色 作品 发售日", "basic", 10);
  addQuery(raw + " character game visual novel release date", "basic", 10);

  std::vector<WebSearchResult> results;
  std::set<std::string> seenUrls;
  auto runQueries = [&](std::size_t begin) {
    for (std::size_t index = begin; index < queries.size(); ++index) {
      const auto& query = queries[index];
      try {
        nlohmann::json request{
            {"query", query.text},
            {"search_depth", query.depth},
            {"max_results", query.maxResults},
            {"include_answer", false},
            {"include_raw_content", false},
        };
        const auto response = http_->postJson(
            "https://api.tavily.com/search", request.dump(),
            {"Authorization: Bearer " + config_.tavilyApiKey}, 2);
        const auto body = nlohmann::json::parse(response.body);
        for (const auto& item : body.value("results", nlohmann::json::array())) {
          const auto url = item.value("url", "");
          if (url.empty() || !seenUrls.insert(url).second) continue;
          results.push_back({query.text, url, item.value("title", ""),
                             item.value("content", ""), item.value("score", 0.0)});
        }
      } catch (const std::exception& error) {
        const std::string message = error.what();
        if (message.find("status=401") != std::string::npos ||
            message.find("status=403") != std::string::npos ||
            message.find("status=429") != std::string::npos) {
          throw;
        }
        std::cerr << "警告：网页查询失败，继续处理其他查询：" << message << "\n";
      }
    }
  };

  runQueries(0);
  auto verified =
      evaluateWebEvidence(nomination, localCandidates, results, config_.matching, nullptr);
  if (verified.empty() && queries.size() < config_.matching.webMaxQueries) {
    const auto deepBegin = queries.size();
    std::vector<Candidate> shortlist = localCandidates;
    std::sort(shortlist.begin(), shortlist.end(), [](const Candidate& left,
                                                     const Candidate& right) {
      return left.score > right.score;
    });
    std::set<std::string> identities;
    std::size_t selected = 0;
    for (const auto& candidate : shortlist) {
      if (selected >= 3 || candidate.characterName.empty() || candidate.workTitle.empty()) break;
      const auto identity =
          normalizeText(candidate.characterName) + "\n" + normalizeText(candidate.workTitle);
      if (!identities.insert(identity).second) continue;
      addQuery("\"" + candidate.characterName + "\" \"" + candidate.workTitle +
                   "\" character release date 発売日",
               "advanced", config_.matching.webMaxResults);
      ++selected;
    }
    if (localCandidates.empty()) {
      for (const auto& [character, work] : candidateSplits(nomination.rawText)) {
        if (work.empty()) continue;
        addQuery("\"" + character + "\" \"" + work +
                     "\" character release date 発売日",
                 "advanced", config_.matching.webMaxResults);
      }
    }
    if (!shortlist.empty() && !shortlist.front().workTitle.empty()) {
      addQuery("\"" + shortlist.front().workTitle +
                   "\" original release date 初回 発売日",
               "advanced", config_.matching.webMaxResults);
    }
    runQueries(deepBegin);
  }

  std::vector<WebEvidence> audit;
  verified = evaluateWebEvidence(nomination, localCandidates, results, config_.matching, &audit);
  if (database_ && database_->available()) {
    for (const auto& evidence : audit) {
      try {
        database_->saveWebEvidence(evidence);
      } catch (...) {
        // Evidence persistence is best-effort and must not affect matching.
      }
    }
  }
  return verified;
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
  const bool webVerified = best.evidenceGrade == EvidenceGrade::Authoritative ||
                           best.evidenceGrade == EvidenceGrade::TrustedConsensus;
  const bool verifiedConflict = webVerified && std::any_of(
      result.candidates.begin() + 1, result.candidates.end(), [&](const Candidate& candidate) {
        return candidate.candidateId != best.candidateId &&
               (candidate.evidenceGrade == EvidenceGrade::Authoritative ||
                candidate.evidenceGrade == EvidenceGrade::TrustedConsensus);
      });
  if (best.score >= config_.matching.confirmThreshold && (enoughGap || webVerified) &&
      !verifiedConflict && best.earliestYear &&
      !best.characterName.empty() && !best.workTitle.empty()) {
    result.status = ResolutionStatus::Confirmed;
    result.selected = best;
    result.reason = best.reason;
  } else {
    result.status = ResolutionStatus::Ambiguous;
    result.reason = !best.earliestYear
                        ? "最高分候选缺少可信发行年份"
                        : (verifiedConflict ? "多个候选分别获得可信网页支持，存在证据冲突"
                                            : "候选分数或领先差距不足，需要人工确认");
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
  std::vector<const Candidate*> ranked;
  ranked.reserve(candidates.size());
  for (const auto& candidate : candidates) ranked.push_back(&candidate);
  std::sort(ranked.begin(), ranked.end(), [](const Candidate* left, const Candidate* right) {
    return left->score > right->score;
  });
  const bool bestComplete = !ranked.empty() && ranked.front()->earliestYear &&
                            !ranked.front()->characterName.empty() &&
                            !ranked.front()->workTitle.empty();
  const bool bestAboveThreshold = !ranked.empty() &&
                                  ranked.front()->score >= config_.matching.confirmThreshold;
  const bool bestHasGap = ranked.size() < 2 ||
                          ranked.front()->score - ranked[1]->score >=
                              config_.matching.minimumGap;
  const bool needsSearchEvidence =
      ranked.empty() || !bestComplete || !bestAboveThreshold || !bestHasGap;
  if (needsSearchEvidence && config_.matching.enableOnlineFallback &&
      config_.tavilyApiKey.empty() && !missingTavilyWarned_) {
    std::cerr << "警告：未配置 TAVILY_API_KEY，模糊条目只能使用 VNDB 在线补充，"
                 "不会执行全网可信搜索\n";
    missingTavilyWarned_ = true;
  }
  if (needsSearchEvidence && http_ && !config_.tavilyApiKey.empty() && !tavilyDisabled_) {
    try {
      auto web = tavilyEvidence(nomination, candidates);
      candidates.insert(candidates.end(), std::make_move_iterator(web.begin()),
                        std::make_move_iterator(web.end()));
      deduplicateCandidates(candidates);
    } catch (const std::exception& error) {
      // Authentication and exhausted quotas should not produce hundreds of
      // repeated requests; transient per-query failures are handled above.
      std::cerr << "警告：Tavily 认证、额度或限流不可用，后续条目不再发起全网搜索："
                << error.what() << "\n";
      tavilyDisabled_ = true;
    }
  }
  auto result = choose(nomination, std::move(candidates));
  if (database_ && database_->available() && result.status == ResolutionStatus::Confirmed &&
      result.selected &&
      (result.selected->source == "vndb-live" || result.selected->source == "web-verified" ||
       result.selected->evidenceGrade == EvidenceGrade::Authoritative ||
       result.selected->evidenceGrade == EvidenceGrade::TrustedConsensus)) {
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
