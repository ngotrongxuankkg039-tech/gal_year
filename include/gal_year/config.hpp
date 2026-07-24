#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace gal_year {

enum class WebSearchMode { Free, Hybrid, Tavily };

WebSearchMode parseWebSearchMode(std::string_view value);
std::string_view toString(WebSearchMode mode);

struct DatabaseConfig {
  std::string host{"127.0.0.1"};
  unsigned port{3306};
  std::string name{"gal_character_year"};
  std::string user;
  std::string password;
  std::string pluginDirectory;
};

struct MatchingConfig {
  bool enableOnlineFallback{true};
  double confirmThreshold{0.90};
  double minimumGap{0.08};
  double tavilyThreshold{0.70};
  WebSearchMode webSearchMode{WebSearchMode::Free};
  unsigned freeMaxQueries{4};
  unsigned freeRequestTimeoutSeconds{12};
  unsigned webMaxResults{10};
  unsigned webMaxQueries{1};
  std::string searxngUrl{"http://127.0.0.1:8080"};
  std::vector<std::string> authoritativeDomains{
      "store.steampowered.com", "dlsite.com"};
  std::vector<std::string> trustedDomains{
      "vndb.org", "bangumi.tv", "bgm.tv", "store.steampowered.com", "dlsite.com",
      "wikipedia.org", "wikidata.org", "moegirl.org.cn", "fandom.com", "getchu.com",
      "erogamescape.dyndns.org", "steamdb.info"};
  std::vector<std::string> blockedDomains{
      "youtube.com", "youtu.be", "bilibili.com", "reddit.com", "tieba.baidu.com",
      "weibo.com", "twitter.com", "x.com", "facebook.com", "tiktok.com", "discord.com"};
};

struct AppConfig {
  DatabaseConfig database;
  MatchingConfig matching;
  std::string bangumiUserAgent{"gal-year/0.1.0"};
  std::string bangumiToken;
  std::string tavilyApiKey;
  std::filesystem::path dataDirectory{"data"};
  bool databaseConfigured() const { return !database.user.empty(); }
};

AppConfig loadConfig(const std::filesystem::path& path = {});

}  // namespace gal_year
