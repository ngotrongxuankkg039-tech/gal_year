#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace gal_year {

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
  unsigned webMaxResults{20};
  unsigned webMaxQueries{6};
  std::vector<std::string> authoritativeDomains{
      "store.steampowered.com", "dlsite.com"};
  std::vector<std::string> trustedDomains{
      "vndb.org", "bangumi.tv", "bgm.tv", "store.steampowered.com", "dlsite.com"};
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
