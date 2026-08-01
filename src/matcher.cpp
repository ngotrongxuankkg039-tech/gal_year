#include "gal_year/matcher.hpp"

#include "gal_year/text.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <iostream>
#include <map>
#include <regex>
#include <set>
#include <sstream>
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

bool listedDomain(const std::string& domain, const std::vector<std::string>& values) {
  return std::any_of(values.begin(), values.end(), [&](const std::string& allowed) {
    return domain == allowed ||
           (domain.size() > allowed.size() && domain.ends_with("." + allowed));
  });
}

enum class DomainTrust {
  Blocked,
  Untrusted,
  Trusted,
  DetectedOfficial,
  Authoritative,
};

DomainTrust domainTrust(const std::string& domain, const MatchingConfig& config) {
  if (domain.empty() || listedDomain(domain, config.blockedDomains)) return DomainTrust::Blocked;
  if (listedDomain(domain, config.authoritativeDomains)) return DomainTrust::Authoritative;
  if (listedDomain(domain, config.trustedDomains)) return DomainTrust::Trusted;
  return DomainTrust::Untrusted;
}


bool hasSourceMarker(std::string_view text, const auto& markers) {
  const auto normalized = normalizeText(text);
  return std::any_of(markers.begin(), markers.end(), [&](const std::string& marker) {
    return normalized.find(marker) != std::string::npos;
  });
}

bool looksLikeMarketingPage(std::string_view text) {
  static const std::array<std::string, 10> markers{
      "coupon", "promo code", "affiliate", "sponsored", "buy now", "discount",
      "优惠", "代购", "返利", "广告"};
  const auto normalized = normalizeText(text);
  return hasSourceMarker(text, markers) ||
         normalized.find("\xE4\xBC\x98\xE6\x83\xA0") != std::string::npos ||
         normalized.find("\xE4\xBB\xA3\xE8\xB4\xAD") != std::string::npos ||
         normalized.find("\xE8\xBF\x94\xE5\x88\xA9") != std::string::npos ||
         normalized.find("\xE5\xB9\xBF\xE5\x91\x8A") != std::string::npos;
}

bool looksLikeOfficialPage(std::string_view text) {
  static const std::array<std::string, 9> markers{
      "official", "official website", "official site", "publisher", "developer",
      "\\u5b98\\u7f51", "\\u5b98\\u65b9\\u7f51\\u7ad9",
      "\\u516c\\u5f0f\\u30b5\\u30a4\\u30c8", "\\u30aa\\u30d5\\u30a3\\u30b7\\u30e3\\u30eb"};
  const auto normalized = normalizeText(text);
  return hasSourceMarker(text, markers) ||
         normalized.find("\xE5\xAE\x98\xE7\xBD\x91") != std::string::npos ||
         normalized.find("\xE5\xAE\x98\xE6\x96\xB9\xE7\xBD\x91\xE7\xAB\x99") != std::string::npos ||
         normalized.find("\xE5\x85\xAC\xE5\xBC\x8F\xE3\x82\xB5\xE3\x82\xA4\xE3\x83\x88") != std::string::npos ||
         normalized.find("\xE3\x82\xAA\xE3\x83\x95\xE3\x82\xA3\xE3\x82\xB7\xE3\x83\xA3\xE3\x83\xAB") != std::string::npos;
}

DomainTrust evidenceTrust(const std::string& domain, std::string_view text,
                         const MatchingConfig& config) {
  const auto declared = domainTrust(domain, config);
  if (declared == DomainTrust::Blocked) return declared;
  if (looksLikeMarketingPage(text)) return DomainTrust::Blocked;
  if (declared != DomainTrust::Untrusted) return declared;
  // Official domains vary. A newly discovered official-looking page is eligible
  // for a single-source confirmation, but remains distinguishable in the audit.
  if (looksLikeOfficialPage(text)) return DomainTrust::DetectedOfficial;
  return DomainTrust::Untrusted;
}

bool canConfirmFrom(DomainTrust trust) {
  return trust == DomainTrust::Trusted || trust == DomainTrust::DetectedOfficial ||
         trust == DomainTrust::Authoritative;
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
  if (listedDomain(domain, {"wikipedia.org", "wikidata.org"})) return "wikimedia";
  if (listedDomain(domain, {"store.steampowered.com", "steamdb.info"})) return "steam";
  for (const auto& root : config.authoritativeDomains) {
    if (listedDomain(domain, {root})) return root;
  }
  for (const auto& root : config.trustedDomains) {
    if (listedDomain(domain, {root})) return root;
  }
  std::vector<std::string> labels;
  std::size_t begin = 0;
  while (begin < domain.size()) {
    const auto end = domain.find('.', begin);
    labels.push_back(domain.substr(begin, end == std::string::npos ? end : end - begin));
    if (end == std::string::npos) break;
    begin = end + 1;
  }
  if (labels.size() <= 2) return domain;
  static const std::set<std::string> countrySecondLevel{
      "ac", "co", "com", "edu", "gov", "net", "org"};
  const bool threeLabels = labels.back().size() == 2 &&
                           countrySecondLevel.contains(labels[labels.size() - 2]) &&
                           labels.size() >= 3;
  const auto first = labels.size() - (threeLabels ? 3 : 2);
  std::string family;
  for (std::size_t index = first; index < labels.size(); ++index) {
    if (!family.empty()) family += '.';
    family += labels[index];
  }
  return family;
}

EvidenceGrade consensusGrade(const std::vector<std::size_t>& indexes,
                             const auto& prepared) {
  std::set<std::string> trusted;
  bool authoritative = false;
  bool detectedOfficial = false;
  for (const auto index : indexes) {
    const auto& item = prepared[index];
    authoritative = authoritative || item.trust == DomainTrust::Authoritative;
    detectedOfficial = detectedOfficial || item.trust == DomainTrust::DetectedOfficial;
    if (item.trust == DomainTrust::Trusted) trusted.insert(item.evidence.sourceFamily);
  }
  if (authoritative) return EvidenceGrade::Authoritative;
  if (detectedOfficial) return EvidenceGrade::DetectedOfficial;
  if (trusted.size() >= 2) {
    return EvidenceGrade::TrustedConsensus;
  }
  return EvidenceGrade::None;
}

bool isVerifiedGrade(EvidenceGrade grade) {
  return grade == EvidenceGrade::Authoritative || grade == EvidenceGrade::DetectedOfficial ||
         grade == EvidenceGrade::TrustedConsensus;
}

double verifiedScore(EvidenceGrade grade) {
  switch (grade) {
    case EvidenceGrade::Authoritative: return 0.96;
    case EvidenceGrade::DetectedOfficial: return 0.95;
    case EvidenceGrade::TrustedConsensus: return 0.94;
    default: return 0.92;
  }
}

std::string relationConfirmationReason(EvidenceGrade grade) {
  switch (grade) {
    case EvidenceGrade::Authoritative:
      return "权威网页确认基础库角色—作品关系；年份沿用基础库最早记录";
    case EvidenceGrade::DetectedOfficial:
      return "动态识别官网确认基础库角色—作品关系；年份沿用基础库最早记录";
    case EvidenceGrade::TrustedConsensus:
      return "独立可信来源形成角色—作品共识；年份沿用基础库最早记录";
    default: return "网页证据不足，保留待确认";
  }
}

std::string tripleConfirmationReason(EvidenceGrade grade) {
  switch (grade) {
    case EvidenceGrade::Authoritative:
      return "权威网页包含完整角色—作品—原始发行年份证据";
    case EvidenceGrade::DetectedOfficial:
      return "动态识别官网包含完整角色—作品—原始发行年份证据";
    case EvidenceGrade::TrustedConsensus:
      return "独立可信来源给出一致的角色—作品—原始发行年份";
    default: return "网页证据不足，保留待确认";
  }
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
      character + " 登场于 " + work,
      character + " 登場於" + work,
      character + " 登場於 " + work,
      character + " 是" + work + "中的角色",
      character + " 是 " + work + " 中的角色",
      character + "是" + work + "中的角色",
      character + "は" + work + "の登場人物",
      character + " は " + work + " の登場人物",
      character + " appears in " + work,
      character + " is a character in " + work,
      work + " 角色 " + character,
      work + " 角色介绍 " + character,
      work + " 中的角色 " + character,
      work + " 登场角色 " + character,
      work + " 登場人物 " + character,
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

std::string urlEncode(std::string_view value) {
  static constexpr char hex[] = "0123456789ABCDEF";
  std::string encoded;
  encoded.reserve(value.size() * 3);
  for (const unsigned char ch : value) {
    if (std::isalnum(ch) || ch == '-' || ch == '_' || ch == '.' || ch == '~') {
      encoded.push_back(static_cast<char>(ch));
    } else {
      encoded.push_back('%');
      encoded.push_back(hex[ch >> 4]);
      encoded.push_back(hex[ch & 0x0f]);
    }
  }
  return encoded;
}

std::string htmlToText(std::string value) {
  value = std::regex_replace(value, std::regex("<[^>]*>"), " ");
  const std::vector<std::pair<std::string, std::string>> entities{
      {"&quot;", "\""}, {"&#039;", "'"}, {"&amp;", "&"},
      {"&lt;", "<"}, {"&gt;", ">"}, {"&nbsp;", " "}};
  for (const auto& [entity, replacement] : entities) {
    std::size_t position = 0;
    while ((position = value.find(entity, position)) != std::string::npos) {
      value.replace(position, entity.size(), replacement);
      position += replacement.size();
    }
  }
  return displayClean(value);
}

std::string sparqlLiteral(std::string value) {
  std::string escaped;
  escaped.reserve(value.size());
  for (const char ch : value) {
    if (ch == '\\' || ch == '"') escaped.push_back('\\');
    if (ch == '\n' || ch == '\r') escaped.push_back(' ');
    else escaped.push_back(ch);
  }
  return escaped;
}

}  // namespace

std::vector<WebSearchResult> parseSearxngResponse(std::string_view query,
                                                  std::string_view responseBody,
                                                  std::size_t maxResults) {
  const auto body = nlohmann::json::parse(responseBody);
  if (!body.contains("results") || !body.at("results").is_array()) {
    throw std::runtime_error("SearXNG 响应缺少 results 数组");
  }

  std::vector<WebSearchResult> results;
  std::unordered_set<std::string> seenUrls;
  for (const auto& item : body.at("results")) {
    if (results.size() >= maxResults) break;
    if (!item.is_object()) continue;
    const auto url = item.contains("url") && item.at("url").is_string()
                         ? item.at("url").get<std::string>()
                         : std::string{};
    if (url.empty() || !seenUrls.insert(url).second) continue;
    const auto title = item.contains("title") && item.at("title").is_string()
                           ? htmlToText(item.at("title").get<std::string>())
                           : std::string{};
    const auto snippet = item.contains("content") && item.at("content").is_string()
                             ? htmlToText(item.at("content").get<std::string>())
                             : std::string{};
    if (title.empty() && snippet.empty()) continue;

    // SearXNG combines scores from unlike engines, so only use result order for
    // relevance. Trust and confirmation still come from the destination domain.
    const auto rankScore = std::max(0.75, 0.95 - 0.01 * results.size());
    results.push_back(
        {std::string(query), std::move(url), title, snippet, rankScore});
  }
  return results;
}

std::vector<Candidate> evaluateWebEvidence(const Nomination& nomination,
                                           const std::vector<Candidate>& localCandidates,
                                           const std::vector<WebSearchResult>& searchResults,
                                           const MatchingConfig& config,
                                           std::vector<WebEvidence>* audit) {
  struct Prepared {
    WebEvidence evidence;
    std::string normalizedText;
    DomainTrust trust{DomainTrust::Blocked};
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
    value.trust = evidenceTrust(value.evidence.domain, value.normalizedText, config);
    value.evidence.grade = value.trust == DomainTrust::Authoritative
                                ? EvidenceGrade::Authoritative
                                : (value.trust == DomainTrust::DetectedOfficial
                                       ? EvidenceGrade::DetectedOfficial
                                       : (value.trust == DomainTrust::Trusted
                                              ? EvidenceGrade::SingleTrusted
                                              : EvidenceGrade::None));
    if (item.query.starts_with("free-error:")) {
      value.evidence.decisionReason = "免费来源查询失败：" + item.snippet;
    } else if (item.score < config.tavilyThreshold) {
      value.evidence.decisionReason = "搜索相关度低于阈值";
    } else if (value.trust == DomainTrust::Blocked) {
      value.evidence.decisionReason = "屏蔽来源，仅保留审计，不参与确认";
    } else if (value.trust == DomainTrust::Untrusted) {
      value.evidence.decisionReason = "unrecognized source; audit only";
    }
    prepared.push_back(std::move(value));
  }

  std::vector<Candidate> candidates;
  std::vector<bool> matched(prepared.size());
  for (const auto& local : localCandidates) {
    const auto character = normalizeText(local.characterName);
    const auto work = normalizeText(local.workTitle);
    if (character.empty() || work.empty()) continue;
    std::vector<std::size_t> supporting;
    for (std::size_t index = 0; index < prepared.size(); ++index) {
      auto& item = prepared[index];
      if (item.evidence.score < config.tavilyThreshold ||
           !canConfirmFrom(item.trust) ||
          !containsExplicitRelation(item.normalizedText, character, work)) {
        continue;
      }
      matched[index] = true;
      supporting.push_back(index);
      item.evidence.matchedCharacter = local.characterName;
      item.evidence.matchedWork = local.workTitle;
    }
    const auto grade = consensusGrade(supporting, prepared);
    if (grade == EvidenceGrade::None) continue;
    Candidate verified = local;
    verified.evidenceGrade = grade;
    verified.score = verifiedScore(grade);
    verified.reason = relationConfirmationReason(grade);
    for (const auto index : supporting) {
      auto& evidence = prepared[index].evidence;
      evidence.accepted = true;
      evidence.grade = grade;
      evidence.decisionReason = verified.reason;
      appendEvidenceUrl(verified.evidenceUrl, evidence.url);
    }
    candidates.push_back(std::move(verified));
  }

  {
    const auto splits = candidateSplits(nomination.rawText);
    for (const auto& [characterName, workTitle] : splits) {
      const auto character = normalizeText(characterName);
      const auto work = normalizeText(workTitle);
      if (character.empty() || work.empty()) continue;
      std::map<int, std::vector<std::size_t>> byYear;
      for (std::size_t index = 0; index < prepared.size(); ++index) {
        auto& item = prepared[index];
        if (item.evidence.score < config.tavilyThreshold ||
             !canConfirmFrom(item.trust) || !item.evidence.extractedYear ||
            !containsExplicitRelation(item.normalizedText, character, work)) {
          continue;
        }
        matched[index] = true;
        item.evidence.matchedCharacter = characterName;
        item.evidence.matchedWork = workTitle;
        byYear[*item.evidence.extractedYear].push_back(index);
      }
      if (byYear.size() != 1) {
        if (byYear.size() > 1) {
          for (const auto& [ignoredYear, indexes] : byYear) {
            (void)ignoredYear;
            for (const auto index : indexes) {
              prepared[index].evidence.decisionReason = "多个可信页面给出的发行年份冲突";
            }
          }
        }
        continue;
      }
      const auto& [year, indexes] = *byYear.begin();
      const auto grade = consensusGrade(indexes, prepared);
      if (grade == EvidenceGrade::None) continue;
      Candidate verified;
      verified.source = "web-verified";
      verified.characterExternalId = sha256Text(character).substr(0, 16);
      verified.characterName = displayClean(characterName);
      verified.workExternalId = sha256Text(work).substr(0, 16);
      verified.workTitle = displayClean(workTitle);
      verified.earliestYear = year;
      verified.score = verifiedScore(grade);
      verified.evidenceGrade = grade;
      verified.reason = tripleConfirmationReason(grade);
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
        if (!matched[index]) {
          item.decisionReason = "未找到明确的角色—作品关系或缺少发行年份";
        } else if (prepared[index].trust == DomainTrust::Trusted) {
          item.decisionReason = "可信单源证据，等待第二个独立来源";
        } else if (prepared[index].trust == DomainTrust::Untrusted) {
          item.decisionReason = "未识别来源，仅保留审计，不参与确认";
        } else {
          item.decisionReason = "证据不足，保留待确认";
        }
      }
      audit->push_back(std::move(item));
    }
  }
  deduplicateCandidates(candidates);
  return candidates;
}

Matcher::Matcher(Database* database, const AppConfig& config)
    : database_(database), config_(config) {
  if (config.matching.enableOnlineFallback) {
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
  const auto timeout = static_cast<long>(config_.matching.freeRequestTimeoutSeconds);
  const auto connectTimeout = std::min(5L, timeout);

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
                                            request.dump(), {}, 0, timeout,
                                            connectTimeout);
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

std::vector<Candidate> Matcher::freeEvidence(
    const Nomination& nomination, const std::vector<Candidate>& localCandidates) {
  if (!http_ || !config_.matching.enableOnlineFallback ||
      config_.matching.freeMaxQueries == 0) {
    return {};
  }

  std::vector<std::pair<std::string, std::string>> hints;
  std::set<std::string> seenHints;
  auto addHint = [&](const std::string& character, const std::string& work) {
    const auto identity = normalizeText(character) + "\n" + normalizeText(work);
    if (character.empty() || work.empty() || !seenHints.insert(identity).second) return;
    hints.emplace_back(displayClean(character), displayClean(work));
  };
  std::vector<Candidate> ranked = localCandidates;
  std::sort(ranked.begin(), ranked.end(), [](const Candidate& left, const Candidate& right) {
    return left.score > right.score;
  });
  for (const auto& candidate : ranked) {
    addHint(candidate.characterName, candidate.workTitle);
    if (hints.size() >= 2) break;
  }
  for (const auto& [character, work] : candidateSplits(nomination.rawText)) {
    addHint(character, work);
    if (hints.size() >= 6) break;
  }
  if (hints.empty()) return {};

  std::vector<WebSearchResult> results;
  std::set<std::string> seenUrls;
  unsigned providersQueried = 0;
  const auto timeout = static_cast<long>(config_.matching.freeRequestTimeoutSeconds);
  const auto connectTimeout = std::min(5L, timeout);
  auto mayQuery = [&] { return providersQueried < config_.matching.freeMaxQueries; };
  auto append = [&](WebSearchResult result) {
    if (result.url.empty() || !seenUrls.insert(result.url).second) return;
    results.push_back(std::move(result));
  };
  auto failure = [&](const std::string& provider, const std::string& url,
                     const std::exception& error) {
    append({"free-error:" + provider, url, provider + " 查询失败", error.what(), 0.0});
  };
  auto verifiedNow = [&] {
    return evaluateWebEvidence(nomination, localCandidates, results, config_.matching, nullptr);
  };

  auto verified = verifiedNow();
  if (verified.empty() && mayQuery() && !config_.matching.searxngUrl.empty() &&
      !searxngDisabled_) {
    ++providersQueried;
    const auto& [characterHint, workHint] = hints.front();
    const auto query = displayClean(characterHint + " " + workHint);
    try {
      const auto cacheKey = normalizeText(query);
      auto cached = searxngCache_.find(cacheKey);
      if (cached == searxngCache_.end()) {
        auto endpoint = config_.matching.searxngUrl;
        while (!endpoint.empty() && endpoint.back() == '/') endpoint.pop_back();
        if (!endpoint.ends_with("/search")) endpoint += "/search";
        endpoint += "?q=" + urlEncode(query) +
                    "&format=json&language=all&safesearch=0";
        auto parsed = parseSearxngResponse(
            query,
            http_->get(endpoint, {"Accept: application/json"}, 0, timeout,
                       connectTimeout)
                .body,
            config_.matching.webMaxResults);
        cached = searxngCache_.emplace(cacheKey, std::move(parsed)).first;
      }
      for (const auto& result : cached->second) append(result);
    } catch (const std::exception& error) {
      failure("SearXNG", config_.matching.searxngUrl, error);
      std::cerr << "警告：本机 SearXNG 不可用，后续条目跳过该来源："
                << error.what() << "\n";
      searxngDisabled_ = true;
    }
  }

  verified = verifiedNow();
  if (verified.empty() && mayQuery()) {
    ++providersQueried;
    try {
      for (std::size_t hintIndex = 0; hintIndex < std::min<std::size_t>(2, hints.size());
           ++hintIndex) {
        const auto beforeHint = results.size();
        const auto& [characterHint, workHint] = hints[hintIndex];
        nlohmann::json request{{"keyword", workHint},
                               {"filter", {{"type", nlohmann::json::array({4})}}}};
        const auto response = http_->postJson("https://api.bgm.tv/v0/search/subjects",
                                              request.dump(), {}, 0, timeout,
                                              connectTimeout);
        const auto body = nlohmann::json::parse(response.body);
        std::size_t checked = 0;
        for (const auto& subject : body.value("data", nlohmann::json::array())) {
          if (++checked > 3) break;
          const auto id = subject.value("id", 0);
          const auto name = subject.value("name", "");
          const auto nameCn = subject.value("name_cn", "");
          const auto expectedWork = normalizeText(workHint);
          if (id <= 0 || (normalizeText(name) != expectedWork &&
                          normalizeText(nameCn) != expectedWork)) {
            continue;
          }
          const auto characters = nlohmann::json::parse(
              http_->get("https://api.bgm.tv/v0/subjects/" + std::to_string(id) +
                             "/characters",
                         {}, 0, timeout, connectTimeout)
                  .body);
          for (const auto& character : characters) {
            const auto characterName = character.value("name", "");
            if (normalizeText(characterName) != normalizeText(characterHint)) continue;
            const auto workTitle = nameCn.empty() ? name : nameCn;
            std::string snippet = characterName + " is a character in " + workTitle;
            const auto date = subject.value("date", "");
            if (date.size() >= 4 && std::isdigit(static_cast<unsigned char>(date[0]))) {
              snippet += ", released in " + date.substr(0, 4);
            }
            append({"Bangumi 免费结构化查询", "https://bgm.tv/subject/" + std::to_string(id),
                    characterName + " - " + workTitle, snippet, 0.96});
          }
        }
        if (results.size() > beforeHint) break;
      }
    } catch (const std::exception& error) {
      failure("Bangumi", "https://api.bgm.tv/", error);
    }
  }

  verified = verifiedNow();
  if (verified.empty() && mayQuery()) {
    ++providersQueried;
    try {
      for (std::size_t hintIndex = 0; hintIndex < std::min<std::size_t>(2, hints.size());
           ++hintIndex) {
        const auto beforeHint = results.size();
        const auto& [characterHint, workHint] = hints[hintIndex];
        const auto character = sparqlLiteral(characterHint);
        const auto work = sparqlLiteral(workHint);
        const std::string sparql =
            "SELECT ?character ?characterLabel ?work ?workLabel ?date WHERE { "
            "?character wdt:P1441 ?work; rdfs:label ?characterLabel. "
            "?work rdfs:label ?workLabel. OPTIONAL { ?work wdt:P577 ?date. } "
            "FILTER(LANG(?characterLabel) IN ('zh','ja','en')) "
            "FILTER(LANG(?workLabel) IN ('zh','ja','en')) "
            "FILTER(LCASE(STR(?characterLabel)) = LCASE(\"" + character + "\")) "
            "FILTER(LCASE(STR(?workLabel)) = LCASE(\"" + work + "\")) } LIMIT 5";
        const auto endpoint = "https://query.wikidata.org/sparql?format=json&query=" +
                              urlEncode(sparql);
        const auto body = nlohmann::json::parse(
            http_->get(endpoint, {"Accept: application/sparql-results+json"}, 0,
                       timeout, connectTimeout)
                .body);
        for (const auto& binding :
             body.value("results", nlohmann::json::object())
                 .value("bindings", nlohmann::json::array())) {
          const auto characterName = binding.value("characterLabel", nlohmann::json::object())
                                         .value("value", characterHint);
          const auto workTitle = binding.value("workLabel", nlohmann::json::object())
                                     .value("value", workHint);
          auto entityUrl = binding.value("character", nlohmann::json::object())
                               .value("value", "https://www.wikidata.org/");
          std::string snippet = characterName + " is a character in " + workTitle;
          const auto date = binding.value("date", nlohmann::json::object()).value("value", "");
          static const std::regex yearPattern(R"(((?:19|20)[0-9]{2}))");
          std::smatch year;
          if (std::regex_search(date, year, yearPattern)) {
            snippet += ", released in " + year[1].str();
          }
          append({"Wikidata 免费结构化查询", entityUrl,
                  characterName + " - " + workTitle, snippet, 0.96});
        }
        if (results.size() > beforeHint) break;
      }
    } catch (const std::exception& error) {
      failure("Wikidata", "https://www.wikidata.org/", error);
    }
  }

  auto queryMediaWiki = [&](const std::string& provider,
                            const std::vector<std::pair<std::string, std::string>>& endpoints) {
    for (const auto& [api, pageBase] : endpoints) {
      const auto beforeEndpoint = results.size();
      const auto& [characterHint, workHint] = hints.front();
      const auto query = characterHint + " \"" + workHint + "\"";
      const auto url = api + "?action=query&list=search&format=json&utf8=1&srlimit=5&srsearch=" +
                       urlEncode(query);
      const auto body = nlohmann::json::parse(
          http_->get(url, {}, 0, timeout, connectTimeout).body);
      for (const auto& item : body.value("query", nlohmann::json::object())
                                   .value("search", nlohmann::json::array())) {
        const auto title = item.value("title", "");
        const auto snippet = htmlToText(item.value("snippet", ""));
        append({provider + " 免费搜索", pageBase + urlEncode(title), title, snippet, 0.88});
      }
      if (results.size() > beforeEndpoint) break;
    }
  };

  verified = verifiedNow();
  if (verified.empty() && mayQuery()) {
    ++providersQueried;
    try {
      queryMediaWiki("Wikipedia",
                     {{"https://zh.wikipedia.org/w/api.php", "https://zh.wikipedia.org/wiki/"},
                      {"https://ja.wikipedia.org/w/api.php", "https://ja.wikipedia.org/wiki/"},
                      {"https://en.wikipedia.org/w/api.php", "https://en.wikipedia.org/wiki/"}});
    } catch (const std::exception& error) {
      failure("Wikipedia", "https://www.wikipedia.org/", error);
    }
  }

  verified = verifiedNow();
  if (verified.empty() && mayQuery()) {
    ++providersQueried;
    try {
      queryMediaWiki("萌娘百科", {{"https://zh.moegirl.org.cn/api.php",
                                    "https://zh.moegirl.org.cn/"}});
    } catch (const std::exception& error) {
      failure("萌娘百科", "https://zh.moegirl.org.cn/", error);
    }
  }

  std::vector<WebEvidence> audit;
  verified = evaluateWebEvidence(nomination, localCandidates, results, config_.matching, &audit);
  if (database_ && database_->available()) {
    for (const auto& evidence : audit) {
      try {
        database_->saveWebEvidence(evidence);
      } catch (...) {
        // 免费来源证据的保存失败不影响当前匹配。
      }
    }
  }
  return verified;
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
    for (const auto& [character, work] : candidateSplits(nomination.rawText)) {
      if (work.empty()) continue;
      addQuery("\"" + character + "\" \"" + work +
                   "\" character release date 発売日",
               "advanced", config_.matching.webMaxResults);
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
  const bool webVerified = isVerifiedGrade(best.evidenceGrade);
  const bool verifiedConflict = webVerified && std::any_of(
      result.candidates.begin() + 1, result.candidates.end(), [&](const Candidate& candidate) {
        return candidate.candidateId != best.candidateId &&
               isVerifiedGrade(candidate.evidenceGrade);
      });
  if (best.score >= config_.matching.confirmThreshold && !verifiedConflict &&
      best.earliestYear &&
      !best.characterName.empty() && !best.workTitle.empty()) {
    result.status = ResolutionStatus::Confirmed;
    result.selected = best;
    result.reason = best.reason;
  } else {
    result.status = ResolutionStatus::Ambiguous;
    result.reason = !best.earliestYear
                        ? "最高分候选缺少可信发行年份"
                        : (verifiedConflict ? "多个候选分别获得可信网页支持，存在证据冲突"
                                            : "候选的角色—作品关系或证据不足，需要人工确认");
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
  auto needsSearchEvidence = [&] {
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
    return ranked.empty() || !bestComplete || !bestAboveThreshold;
  };

  const bool freeMode = config_.matching.webSearchMode == WebSearchMode::Free ||
                        config_.matching.webSearchMode == WebSearchMode::Hybrid;
  if (needsSearchEvidence() && freeMode && config_.matching.enableOnlineFallback) {
    auto free = freeEvidence(nomination, candidates);
    candidates.insert(candidates.end(), std::make_move_iterator(free.begin()),
                      std::make_move_iterator(free.end()));
    deduplicateCandidates(candidates);
  }

  const bool tavilyMode = config_.matching.webSearchMode == WebSearchMode::Hybrid ||
                          config_.matching.webSearchMode == WebSearchMode::Tavily;
  if (needsSearchEvidence() && tavilyMode && config_.matching.enableOnlineFallback &&
      config_.tavilyApiKey.empty() && !missingTavilyWarned_) {
    std::cerr << "警告：未配置 TAVILY_API_KEY，已保留免费来源结果，"
                 "不会执行 Tavily 全网搜索\n";
    missingTavilyWarned_ = true;
  }
  if (needsSearchEvidence() && tavilyMode && http_ && !config_.tavilyApiKey.empty() &&
      !tavilyDisabled_) {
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
       isVerifiedGrade(result.selected->evidenceGrade))) {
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
