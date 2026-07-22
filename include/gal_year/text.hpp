#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace gal_year {

std::string normalizeText(std::string_view input);
std::string displayClean(std::string_view input);
std::vector<std::pair<std::string, std::string>> candidateSplits(std::string_view input);
std::string sha256File(const std::filesystem::path& path);
std::string sha256Text(std::string_view text);
std::string makeCandidateId(std::string_view source, std::string_view characterId,
                            std::string_view workId);

}  // namespace gal_year

