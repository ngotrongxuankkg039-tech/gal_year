#include "gal_year/sync.hpp"

#include "gal_year/http.hpp"
#include "gal_year/text.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <regex>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>
#include <unordered_set>

namespace gal_year {
namespace {

std::optional<int> yearOf(const nlohmann::json& value) {
  if (value.is_null()) return std::nullopt;
  std::string text;
  if (value.is_string()) text = value.get<std::string>();
  else text = value.dump();
  static const std::regex pattern(R"(^((?:19|20)[0-9]{2}))");
  std::smatch match;
  if (!std::regex_search(text, match, pattern)) return std::nullopt;
  return std::stoi(match[1].str());
}

std::vector<std::string> jsonStrings(const nlohmann::json& object, const std::string& key) {
  std::vector<std::string> result;
  if (!object.contains(key) || !object[key].is_array()) return result;
  for (const auto& item : object[key]) if (item.is_string()) result.push_back(item.get<std::string>());
  return result;
}

void addAlias(std::vector<std::string>& aliases, const nlohmann::json& value) {
  if (value.is_string() && !value.get<std::string>().empty()) aliases.push_back(value.get<std::string>());
}

std::vector<std::string> infoboxAliases(const nlohmann::json& object) {
  std::vector<std::string> aliases;
  addAlias(aliases, object.value("name_cn", nlohmann::json{}));
  const auto infobox = object.value("infobox", "");
  if (infobox.empty()) return aliases;
  static const std::regex linePattern(
      R"((?:^|\n)\|?(?:简体中文名|中文名|别名|日文名|英文名)\s*=\s*([^\r\n]+))",
      std::regex::icase);
  for (std::sregex_iterator current(infobox.begin(), infobox.end(), linePattern), end;
       current != end; ++current) {
    const auto alias = displayClean((*current)[1].str());
    if (!alias.empty()) aliases.push_back(alias);
  }
  std::sort(aliases.begin(), aliases.end());
  aliases.erase(std::unique(aliases.begin(), aliases.end()), aliases.end());
  return aliases;
}

std::filesystem::path findDataFile(const std::filesystem::path& root,
                                   const std::vector<std::string>& needles) {
  for (const auto& entry : std::filesystem::recursive_directory_iterator(root)) {
    if (!entry.is_regular_file()) continue;
    auto name = entry.path().filename().string();
    std::transform(name.begin(), name.end(), name.begin(), [](unsigned char ch) {
      return static_cast<char>(std::tolower(ch));
    });
    for (const auto& needle : needles) {
      if (name == needle || name.find(needle) != std::string::npos) return entry.path();
    }
  }
  return {};
}

std::string quoteShell(const std::filesystem::path& path) {
  auto value = path.string();
  std::string quoted = "\"";
  for (const char ch : value) quoted += ch == '"' ? std::string("\\\"") : std::string(1, ch);
  return quoted + "\"";
}

std::filesystem::path extractArchive(const std::filesystem::path& archive,
                                     const std::filesystem::path& destination) {
  std::filesystem::create_directories(destination);
  const auto command = "tar -xf " + quoteShell(std::filesystem::absolute(archive)) +
                       " -C " + quoteShell(std::filesystem::absolute(destination));
  if (std::system(command.c_str()) != 0) {
    throw std::runtime_error("无法解压 Bangumi Archive，请确认系统 tar 可用: " + archive.string());
  }
  return destination;
}

template <typename Callback>
std::size_t readJsonLines(const std::filesystem::path& path, std::optional<int> maxLines,
                          Callback callback) {
  std::ifstream stream(path, std::ios::binary);
  if (!stream) throw std::runtime_error("无法打开 Archive 数据文件: " + path.string());
  std::size_t count = 0;
  std::string line;
  while (std::getline(stream, line)) {
    if (line.empty()) continue;
    callback(nlohmann::json::parse(line));
    ++count;
    if (maxLines && count >= static_cast<std::size_t>(*maxLines)) break;
    if (count % 10000 == 0) std::cout << "  已处理 " << count << " 行\n";
  }
  return count;
}

std::string relationRole(const nlohmann::json& row) {
  const int type = row.value("type", 0);
  if (type == 1) return "main";
  if (type == 2) return "side";
  if (type == 3) return "guest";
  return "appears";
}

}  // namespace

SyncService::SyncService(Database& database, const AppConfig& config)
    : database_(database), config_(config) {}

void SyncService::syncVndb(bool resume, std::optional<int> maxPages) {
  HttpClient http(config_.bangumiUserAgent);
  const auto previous = resume ? database_.inProgressGeneration("vndb") : std::nullopt;
  const auto generation = previous.value_or(database_.beginGeneration("vndb", "vn:v0"));
  auto checkpoint = previous ? database_.checkpoint("vndb") : std::string("vn:v0");
  std::string stage = checkpoint.starts_with("char:") ? "char" : "vn";
  std::string lastId = checkpoint.find(':') != std::string::npos
                           ? checkpoint.substr(checkpoint.find(':') + 1)
                           : (stage == "vn" ? "v0" : "c0");
  int pages = 0;
  try {
    while (true) {
      nlohmann::json request{
          {"filters", nlohmann::json::array()},
          {"sort", "id"}, {"results", 100}, {"page", 1},
      };
      const auto initialCursor = stage == "vn" ? "v0" : "c0";
      if (!lastId.empty() && lastId != initialCursor) {
        request["filters"] = nlohmann::json::array({"id", ">", lastId});
      }
      if (stage == "vn") {
        request["fields"] = "id,title,alttitle,aliases,released";
      } else {
        request["fields"] = "id,name,original,aliases,vns{id,role,release{released}}";
      }
      const auto response = http.postJson("https://api.vndb.org/kana/" +
                                              std::string(stage == "vn" ? "vn" : "character"),
                                          request.dump());
      const auto body = nlohmann::json::parse(response.body);
      const auto results = body.value("results", nlohmann::json::array());
      for (const auto& item : results) {
        lastId = item.value("id", lastId);
        auto aliases = jsonStrings(item, "aliases");
        if (stage == "vn") {
          addAlias(aliases, item.value("alttitle", nlohmann::json{}));
          database_.upsertWork("vndb", item.value("id", ""), item.value("title", ""), aliases,
                               yearOf(item.value("released", nlohmann::json{})), false, generation);
        } else {
          addAlias(aliases, item.value("original", nlohmann::json{}));
          const auto characterId = item.value("id", "");
          database_.upsertCharacter("vndb", characterId, item.value("name", ""), aliases,
                                    generation);
          for (const auto& vn : item.value("vns", nlohmann::json::array())) {
            std::optional<int> releaseYear;
            if (vn.contains("release") && vn["release"].is_object()) {
              releaseYear = yearOf(vn["release"].value("released", nlohmann::json{}));
            }
            database_.upsertRelation("vndb", characterId, vn.value("id", ""),
                                     vn.value("role", ""), releaseYear, generation);
          }
        }
      }
      database_.updateCheckpoint("vndb", generation, stage + ":" + lastId);
      ++pages;
      std::cout << "VNDB " << stage << " page " << pages << ", cursor " << lastId << "\n";
      if (maxPages && pages >= *maxPages) {
        std::cout << "已在 --max-pages 限制处暂停，可用 --resume 继续\n";
        return;
      }
      if (!body.value("more", false)) {
        if (stage == "vn") {
          stage = "char";
          lastId = "c0";
          database_.updateCheckpoint("vndb", generation, "char:c0");
          continue;
        }
        break;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(1200));
    }
    database_.activateGeneration("vndb", generation, lastId);
  } catch (const std::exception& error) {
    database_.failGeneration("vndb", generation, error.what());
    throw;
  }
}

void SyncService::syncBangumi(const std::optional<std::filesystem::path>& archive,
                              std::optional<int> maxLines) {
  HttpClient http(config_.bangumiUserAgent);
  std::filesystem::create_directories(config_.dataDirectory);
  std::filesystem::path archivePath;
  std::string version;
  std::string expectedDigest;
  if (archive) {
    archivePath = *archive;
    version = archivePath.filename().string();
  } else {
    std::cout << "正在获取 Bangumi Archive 版本信息...\n";
    const auto latest = nlohmann::json::parse(
        http.get("https://raw.githubusercontent.com/bangumi/Archive/master/aux/latest.json").body);
    const auto url = latest.value("browser_download_url", "");
    if (url.empty()) throw std::runtime_error("Bangumi latest.json 缺少 browser_download_url");
    version = latest.value("created_at", latest.value("name", "unknown"));
    expectedDigest = latest.value("digest", "");
    if (expectedDigest.starts_with("sha256:")) expectedDigest.erase(0, 7);
    archivePath = config_.dataDirectory / latest.value("name", "bangumi-latest.zip");
    if (!std::filesystem::exists(archivePath)) {
      std::cout << "正在下载 Bangumi Archive（文件较大，请耐心等待）: " << archivePath << "\n";
      http.download(url, archivePath.string());
    } else {
      std::cout << "复用已下载的 Archive: " << archivePath << "\n";
    }
    std::cout << "正在校验 Archive SHA-256...\n";
    if (!expectedDigest.empty() && sha256File(archivePath) != expectedDigest) {
      throw std::runtime_error("Bangumi Archive SHA-256 校验失败");
    }
  }
  if (!std::filesystem::exists(archivePath)) {
    throw std::runtime_error("Bangumi Archive 不存在: " + archivePath.string());
  }

  auto root = archivePath;
  if (std::filesystem::is_regular_file(archivePath)) {
    const auto digest = sha256File(archivePath).substr(0, 16);
    root = config_.dataDirectory / ("bangumi-" + digest);
    if (!std::filesystem::exists(root)) {
      std::cout << "正在解压 Bangumi Archive...\n";
      root = extractArchive(archivePath, root);
    }
  }
  const auto subjectFile = findDataFile(root, {"subject.jsonlines", "subjects.jsonlines"});
  const auto relationFile = findDataFile(root, {"subject-characters.jsonlines", "subject_characters.jsonlines"});
  const auto characterFile = findDataFile(root, {"character.jsonlines", "characters.jsonlines"});
  if (subjectFile.empty() || relationFile.empty() || characterFile.empty()) {
    throw std::runtime_error("Archive 中缺少 subject、character 或 subject-characters 数据文件");
  }

  const auto generation = database_.beginGeneration("bangumi", "subjects:0");
  try {
    std::unordered_set<std::string> gameIds;
    readJsonLines(subjectFile, maxLines, [&](const nlohmann::json& row) {
      if (row.value("type", 0) != 4) return;
      const auto id = std::to_string(row.value("id", 0));
      const auto name = row.value("name", "");
      auto aliases = infoboxAliases(row);
      database_.upsertWork("bangumi", id, name, aliases,
                           yearOf(row.value("date", nlohmann::json{})), row.value("nsfw", false),
                           generation);
      gameIds.insert(id);
    });
    database_.updateCheckpoint("bangumi", generation, "relations:0");

    std::unordered_set<std::string> gameCharacterIds;
    readJsonLines(relationFile, maxLines, [&](const nlohmann::json& row) {
      const auto workId = std::to_string(row.value("subject_id", 0));
      if (!gameIds.contains(workId)) return;
      const auto characterId = std::to_string(row.value("character_id", 0));
      gameCharacterIds.insert(characterId);
      database_.upsertRelation("bangumi", characterId, workId, relationRole(row), std::nullopt,
                               generation);
    });
    database_.updateCheckpoint("bangumi", generation, "characters:0");

    readJsonLines(characterFile, maxLines, [&](const nlohmann::json& row) {
      const auto id = std::to_string(row.value("id", 0));
      if (!gameCharacterIds.contains(id)) return;
      database_.upsertCharacter("bangumi", id, row.value("name", ""), infoboxAliases(row),
                                generation);
    });
    if (maxLines) {
      database_.updateCheckpoint("bangumi", generation, "partial:max-lines");
      std::cout << "已完成受限导入但未切换活动 generation；请不带 --max-lines 执行全量同步\n";
      return;
    }
    database_.activateGeneration("bangumi", generation, version);
  } catch (const std::exception& error) {
    database_.failGeneration("bangumi", generation, error.what());
    throw;
  }
}

}  // namespace gal_year
