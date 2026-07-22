#include "gal_year/text.hpp"

#include <utf8proc.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <set>
#include <sstream>
#include <stdexcept>

namespace gal_year {
namespace {

std::string utf8Map(std::string_view input, utf8proc_option_t options) {
  utf8proc_uint8_t* output = nullptr;
  const auto size = utf8proc_map(reinterpret_cast<const utf8proc_uint8_t*>(input.data()),
                                 static_cast<utf8proc_ssize_t>(input.size()), &output, options);
  if (size < 0) throw std::runtime_error("Unicode 规范化失败");
  std::string result(reinterpret_cast<char*>(output), static_cast<std::size_t>(size));
  std::free(output);
  return result;
}

std::string trimAndCollapse(std::string text) {
  std::string result;
  result.reserve(text.size());
  bool pendingSpace = false;
  for (unsigned char ch : text) {
    if (std::isspace(ch)) {
      pendingSpace = !result.empty();
      continue;
    }
    if (pendingSpace) result.push_back(' ');
    pendingSpace = false;
    result.push_back(static_cast<char>(ch));
  }
  while (!result.empty() && result.back() == ' ') result.pop_back();
  return result;
}

class Sha256 {
 public:
  void update(const std::uint8_t* data, std::size_t length) {
    for (std::size_t i = 0; i < length; ++i) {
      block_[blockLength_++] = data[i];
      if (blockLength_ == 64) {
        transform();
        bitLength_ += 512;
        blockLength_ = 0;
      }
    }
  }

  std::string finish() {
    std::size_t i = blockLength_;
    block_[i++] = 0x80;
    if (i > 56) {
      while (i < 64) block_[i++] = 0;
      transform();
      i = 0;
    }
    while (i < 56) block_[i++] = 0;
    bitLength_ += static_cast<std::uint64_t>(blockLength_) * 8;
    for (int shift = 56; shift >= 0; shift -= 8) block_[i++] = static_cast<std::uint8_t>(bitLength_ >> shift);
    transform();

    std::ostringstream out;
    out << std::hex << std::setfill('0');
    for (const auto value : state_) out << std::setw(8) << value;
    return out.str();
  }

 private:
  static constexpr std::array<std::uint32_t, 64> k_{
      0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
      0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
      0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
      0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
      0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
      0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
      0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
      0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};
  std::array<std::uint32_t, 8> state_{0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,
                                      0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
  std::array<std::uint8_t, 64> block_{};
  std::size_t blockLength_{};
  std::uint64_t bitLength_{};

  static std::uint32_t rotate(std::uint32_t x, std::uint32_t n) { return (x >> n) | (x << (32 - n)); }
  void transform() {
    std::array<std::uint32_t, 64> w{};
    for (std::size_t i = 0; i < 16; ++i) {
      const auto j = i * 4;
      w[i] = (static_cast<std::uint32_t>(block_[j]) << 24) |
             (static_cast<std::uint32_t>(block_[j + 1]) << 16) |
             (static_cast<std::uint32_t>(block_[j + 2]) << 8) | block_[j + 3];
    }
    for (std::size_t i = 16; i < 64; ++i) {
      const auto s0 = rotate(w[i - 15], 7) ^ rotate(w[i - 15], 18) ^ (w[i - 15] >> 3);
      const auto s1 = rotate(w[i - 2], 17) ^ rotate(w[i - 2], 19) ^ (w[i - 2] >> 10);
      w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    auto [a,b,c,d,e,f,g,h] = state_;
    for (std::size_t i = 0; i < 64; ++i) {
      const auto s1 = rotate(e, 6) ^ rotate(e, 11) ^ rotate(e, 25);
      const auto choice = (e & f) ^ (~e & g);
      const auto t1 = h + s1 + choice + k_[i] + w[i];
      const auto s0 = rotate(a, 2) ^ rotate(a, 13) ^ rotate(a, 22);
      const auto majority = (a & b) ^ (a & c) ^ (b & c);
      const auto t2 = s0 + majority;
      h=g; g=f; f=e; e=d+t1; d=c; c=b; b=a; a=t1+t2;
    }
    state_[0]+=a; state_[1]+=b; state_[2]+=c; state_[3]+=d;
    state_[4]+=e; state_[5]+=f; state_[6]+=g; state_[7]+=h;
  }
};

}  // namespace

std::string displayClean(std::string_view input) {
  return trimAndCollapse(utf8Map(input, static_cast<utf8proc_option_t>(UTF8PROC_STABLE | UTF8PROC_COMPAT | UTF8PROC_COMPOSE)));
}

std::string normalizeText(std::string_view input) {
  auto text = trimAndCollapse(utf8Map(input, static_cast<utf8proc_option_t>(
      UTF8PROC_STABLE | UTF8PROC_COMPAT | UTF8PROC_COMPOSE | UTF8PROC_CASEFOLD)));
  const std::array<std::string, 14> punctuation{"，", "、", "。", "；", "：", "·", "•", "・", ",", ";", ":", "!", "！", "?"};
  for (const auto& token : punctuation) {
    std::size_t pos = 0;
    while ((pos = text.find(token, pos)) != std::string::npos) text.replace(pos, token.size(), " ");
  }
  text = trimAndCollapse(text);
  text.erase(std::remove_if(text.begin(), text.end(), [](unsigned char ch) {
    return ch == '(' || ch == ')' || ch == '[' || ch == ']' || ch == '<' || ch == '>';
  }), text.end());
  return trimAndCollapse(text);
}

std::vector<std::pair<std::string, std::string>> candidateSplits(std::string_view input) {
  const auto clean = displayClean(input);
  std::set<std::pair<std::string, std::string>> unique;
  const std::array<std::string, 5> delimiters{"，", ",", "、", ";", "；"};
  for (const auto& delimiter : delimiters) {
    std::size_t pos = 0;
    while ((pos = clean.find(delimiter, pos)) != std::string::npos) {
      const auto left = displayClean(clean.substr(0, pos));
      const auto right = displayClean(clean.substr(pos + delimiter.size()));
      if (!left.empty() && !right.empty()) {
        unique.emplace(left, right);
        unique.emplace(right, left);
      }
      pos += delimiter.size();
    }
  }

  std::vector<std::size_t> spaces;
  for (std::size_t i = 0; i < clean.size(); ++i) if (clean[i] == ' ') spaces.push_back(i);
  if (spaces.size() <= 8) {
    for (const auto pos : spaces) {
      const auto left = displayClean(clean.substr(0, pos));
      const auto right = displayClean(clean.substr(pos + 1));
      if (!left.empty() && !right.empty()) {
        unique.emplace(left, right);
        unique.emplace(right, left);
      }
    }
  }
  return {unique.begin(), unique.end()};
}

std::string sha256Text(std::string_view text) {
  Sha256 sha;
  sha.update(reinterpret_cast<const std::uint8_t*>(text.data()), text.size());
  return sha.finish();
}

std::string sha256File(const std::filesystem::path& path) {
  std::ifstream stream(path, std::ios::binary);
  if (!stream) throw std::runtime_error("无法读取文件用于计算 SHA-256: " + path.string());
  Sha256 sha;
  std::array<char, 64 * 1024> buffer{};
  while (stream) {
    stream.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
    sha.update(reinterpret_cast<const std::uint8_t*>(buffer.data()), static_cast<std::size_t>(stream.gcount()));
  }
  return sha.finish();
}

std::string makeCandidateId(std::string_view source, std::string_view characterId,
                            std::string_view workId) {
  return sha256Text(std::string(source) + "\n" + std::string(characterId) + "\n" + std::string(workId)).substr(0, 24);
}

}  // namespace gal_year

