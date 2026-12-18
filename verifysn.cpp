#include <algorithm>
#include <charconv>
#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#define XXH_INLINE_ALL
#include "xxhash.h"

#include "BS_thread_pool.hpp"

#include "ui.hpp"

namespace fs = std::filesystem;

using ByteBuffer = std::vector<uint8_t>;
using HashMap    = std::unordered_map<std::string, uint64_t>;

std::atomic<uint64_t> g_invalidHashCount = 0, g_fileCount = 0;
UI ui;

// You can change file part numbers. But hash also changes.
struct HashConfig {
  uint64_t partCount     = 16;
  uint64_t partSize      = 4  * 1024; // default: 4 KB
  uint64_t fullThreshold = 64 * 1024; // default: 64 KB
};

struct Options {
  fs::path   hashFile = "hash.txt";
  bool       listAll  = false;
  bool       save     = false;
  uint32_t   threads  = std::clamp( std::thread::hardware_concurrency(), 1u, 8u );
  HashConfig config;
};

// Measure elapsed time in function
template <typename F>
uint64_t measure( F&& func ) {
  auto start = std::chrono::high_resolution_clock::now();
  func();
  auto end = std::chrono::high_resolution_clock::now();
  auto time = std::chrono::duration_cast<std::chrono::milliseconds>(end - start).count();
  return time;
}

std::string toHex(uint64_t hash) {
  return std::format("{:016X}", hash);
}

std::optional<uint64_t> parseU64(std::string_view str, int base = 10) {
  if (str.empty())
    return std::nullopt;

  uint64_t val = 0;
  auto [ptr, ec] = std::from_chars(str.data(), str.data() + str.size(), val, base);

  if (ec != std::errc() || ptr != str.data() + str.size())
    return std::nullopt;

  return val;
}

std::string write_header(const HashConfig& config) {
  return std::format("# verifysn v1 parts {} part_size {} full_threshold {}\n",
                     config.partCount, config.partSize, config.fullThreshold);
}

void parse_header(const std::string& line, HashConfig& config) {
  std::istringstream ss(line);
  std::string sign, magic, version, key;
  uint64_t value = 0;

  ss >> sign >> magic >> version;
  if (version != "v1")
    throw std::runtime_error(std::format("Unsupported header version: {}", version));

  while (ss >> key >> value) {
    if (value == 0)
      continue;

    if (key == "parts")
      config.partCount = value;
    else if (key == "part_size")
      config.partSize = value;
    else if (key == "full_threshold")
      config.fullThreshold = value;
  }
}

// fs::path -> utf8 std::string
std::string pathToUtf8(const fs::path& path) {
  auto utf8 = path.generic_u8string();
  return std::string(reinterpret_cast<const char*>(utf8.data()), utf8.size());
}

// utf8 -> fs::path
fs::path utf8ToPath(std::string_view str) {
  auto s = std::u8string_view(reinterpret_cast<const char8_t*>(str.data()), str.size());
  return fs::path(s);
}

//  Get hash of file.
uint64_t getHash(const fs::path& filename, ByteBuffer& buffer, const HashConfig & config ) {
  std::ifstream file(filename, std::ios::binary);

  if (!file.is_open())
    throw std::runtime_error(std::format("Cannot open file: {}", pathToUtf8(filename)));

  uintmax_t filesize = fs::file_size(filename);

  // filesize <= threshold ? hash(allFile) : hash(samples)
  if (filesize <= config.fullThreshold) {
    buffer.resize(filesize);
    file.read(reinterpret_cast<char*>(buffer.data()), filesize);
  } else {
    uint64_t interval = filesize / config.partCount;
    buffer.assign(config.partSize * (config.partCount + 1), 0);

    for (size_t i = 0; i < config.partCount; i++) {
      uint64_t curr_offset = i * interval;
      file.seekg(curr_offset);

      uint64_t read_size = std::min(config.partSize, filesize - curr_offset);
      file.read(reinterpret_cast<char*>(buffer.data() + i * config.partSize), read_size);
    }

    // Always read the last partSize bytes to catch EOF modifications
    file.seekg(filesize - std::min(config.partSize, filesize));
    file.read(
        reinterpret_cast<char*>(buffer.data() + config.partCount * config.partSize),
        std::min(config.partSize, filesize));
  }

  file.close();

  return XXH3_64bits_withSeed(buffer.data(), buffer.size(), filesize);
}

// Get hash and add to file
void hashFile(const fs::path& filename, const fs::path& relativePath, const Options& opt) {
  uint64_t hash = 0;
  ByteBuffer buf;
  try {
    hash = getHash(filename, buf, opt.config);
  } catch (const std::exception& e) {
    ui.print(MessageTypes::bad, "ERROR", e.what());
    return;
  }

  if (opt.save) {
    std::ofstream hashes(opt.hashFile, std::ios::binary);

    if (!hashes.is_open()) {
      ui.print(MessageTypes::bad, "ERROR", std::format("Failed to open {}", pathToUtf8(opt.hashFile)));
      return;
    }

    hashes << write_header(opt.config);

    hashes << toHex(hash) << " " << pathToUtf8(relativePath) << "\n";
  } else {
    ui.print(MessageTypes::info, "HASH", toHex(hash), pathToUtf8(relativePath));
  }
}

// Get calculated hashes from hashFile to memory.
HashMap loadHash( const fs::path& hashFile, Options &opt ) {
  HashMap hashmap{};

  std::ifstream hashesFile(hashFile);

  if (!hashesFile.is_open()) {
    ui.print(MessageTypes::bad, "ERROR", std::format("{} not found!", pathToUtf8(hashFile)));
    return {};
  }

  std::string line;

  while (std::getline(hashesFile, line)) {
    if (!line.empty() && line.back() == '\r')
      line.pop_back();

    if (line.starts_with("# verifysn ")){
      parse_header(line, opt.config);
      continue;
    }

    if (line.empty() || line[0] == '#')
      continue;

    size_t sp = line.find(' ');
    if (sp == std::string::npos) continue;

    std::string_view tempHash(line.data(), sp);
    std::string tempFilename = line.substr(sp + 1);

    if (auto hex = parseU64(tempHash))
      hashmap[tempFilename] = *hex;
    else
      ui.print(MessageTypes::bad, "ERROR",
                    std::format("Invalid hash in file: {}", tempHash));
  }

  return hashmap;
}

void compare(const fs::path& filename, const fs::path& rootPath, const HashMap& hashmap, const Options& opt, ByteBuffer& buffer) {
  uint64_t hash = 0;
  try {
    hash = getHash(filename, buffer, opt.config);
  } catch (const std::exception& e) {
    g_invalidHashCount++;
    ui.print(MessageTypes::bad, "ERROR", e.what());
    return;
  }

  const auto utf8_filename = pathToUtf8( fs::relative(filename, rootPath) );
  auto it = hashmap.find(utf8_filename);

  if (it == hashmap.end()) {
    g_invalidHashCount++;
    ui.print(MessageTypes::warn, "EXTRA", utf8_filename);
  } else if (it->second != hash) {
    g_invalidHashCount++;
    ui.print(MessageTypes::bad, "MODIFIED", utf8_filename);
  } else if (opt.listAll)
    ui.print(MessageTypes::good, "OK", utf8_filename);
}

// Get hash of directory.
void hashDirectory(const fs::path& path, const Options& opt) {
  std::vector<fs::path> paths;

  for (const auto& files : fs::recursive_directory_iterator(path)) {
    if (!files.is_regular_file())
        continue;

    std::error_code ec;
    if (fs::equivalent(files.path(), opt.hashFile, ec) && !ec)
        continue;

    paths.push_back(files);
    g_fileCount++;
  }

  std::sort( paths.begin(), paths.end() );
  std::vector<std::optional<uint64_t>> results(paths.size());

  BS::thread_pool pool(opt.threads);
  pool.detach_blocks<size_t>( 0, paths.size(), [&](size_t start, size_t end) {
    ByteBuffer buf;

    for ( size_t i = start; i < end; i++ )
      try {
        results[i] = getHash( paths[i], buf, opt.config );
      }
      catch(const std::exception& e) {
        ui.print( MessageTypes::bad, "ERROR", e.what() );
      }

  }
  );
  pool.wait();

  if (opt.save) {
    std::ofstream hashes(opt.hashFile, std::ios::binary);

    if (!hashes.is_open()) {
      ui.print(MessageTypes::bad, "ERROR", std::format("Failed to open {}", pathToUtf8(opt.hashFile)));
      return;
    }

    hashes << write_header(opt.config);

    for (size_t i = 0; i < paths.size(); ++i) {
      if (!results[i])
        continue;
      hashes << toHex(*results[i]) << " " << pathToUtf8(fs::relative(paths[i], path)) << "\n";
    }

  }
  else {
    for (size_t i = 0; i < paths.size(); ++i) {

      if (!results[i]) continue;
      ui.print(MessageTypes::info, "HASH", toHex(*results[i]), pathToUtf8(fs::relative(paths[i], path)));
    }

  }

  ui.info(std::format("Number of files: {}", g_fileCount.load()));
}

//  Compare hash of directory with parallel
void compDirectory(const fs::path& path, Options& opt) {
  const HashMap hashmap = loadHash(opt.hashFile, opt);
  std::vector<fs::path> paths;

  for (const auto& files : fs::recursive_directory_iterator(path)) {
    if (!files.is_regular_file()) continue;

    std::error_code ec;
    if (fs::equivalent(files.path(), opt.hashFile, ec) && !ec) continue;

    paths.push_back(files);
  }

  BS::thread_pool pool(opt.threads);
  pool.detach_blocks<size_t>( 0, paths.size(), [&](size_t start, size_t end) {

    ByteBuffer buf;
    for ( size_t i = start; i < end; i++ )
      compare( paths[i], path, hashmap, opt, buf );

  }
  );
  pool.wait();

  // Check for files saved in hash.txt that no longer exist on disk
  for (const auto& [savedPath, hash] : hashmap) {
    // merge path with saved_path and check
    if (!fs::exists( path / utf8ToPath(savedPath))) {
      g_invalidHashCount++;
      ui.print(MessageTypes::bad, "NOT FOUND", savedPath);
    }
  }
}

// List saved hashes from hashFile
bool listHashes(const fs::path& hashFile) {
  if (!fs::exists(hashFile)) {
    ui.print(MessageTypes::bad, "ERROR", std::format("{} not found!", pathToUtf8(hashFile)));
    return false;
  }

  std::ifstream hashesFile(hashFile);

  if (!hashesFile.is_open()) {
    ui.print(MessageTypes::bad, "ERROR", std::format("Failed to open {}", pathToUtf8(hashFile)));
    return false;
  }

  std::string line;
  while (std::getline(hashesFile, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line.empty() || line[0] == '#') continue;

    size_t sp = line.find(' ');
    if (sp == std::string::npos) continue;

    ui.print(MessageTypes::info, "HASH", line.substr(0, sp), line.substr(sp + 1));
  }
  return true;
}

int main(int argc, const char* argv[]) {

  Options opt;

  try {
    std::vector<std::string_view> args;

    for (int i = 1; i < argc; i++) {
      std::string_view arg = argv[i];

      auto nextArg = [&]() -> std::string_view {
        if (i + 1 >= argc)
          throw std::runtime_error(std::format("Missing value for {}", arg));
        return argv[++i];
      };

      auto nextU64 = [&]() -> uint64_t {
        auto val = parseU64(nextArg());
        if (!val || *val == 0)
          throw std::runtime_error(std::format("Invalid value for {}", arg));
        return *val;
      };

      if      (arg == "--output"    || arg == "-o")  opt.hashFile             = utf8ToPath(nextArg());
      else if (arg == "--list-all"  || arg == "-la") opt.listAll              = true;
      else if (arg == "--threads"   || arg == "-j")  opt.threads              = static_cast<uint32_t>(nextU64());
      else if (arg == "--parts")                     opt.config.partCount     = nextU64();
      else if (arg == "--part-size")                 opt.config.partSize      = nextU64();
      else if (arg == "--threshold")                 opt.config.fullThreshold = nextU64();
      else                                           args.push_back(arg);
    }

    if (args.empty() || args[0] == "--help" || args[0] == "-h") {
      ui.usage();
      return 0;
    }

    // List saved hashes
    if (args.size() == 1 && (args[0] == "--list" || args[0] == "-l")) {
      return listHashes(opt.hashFile) ? 0 : 1;
    }

    // List a hash file or directory
    if (args.size() == 1) {
      fs::path file = utf8ToPath(args[0]);
      if (fs::is_regular_file(file))
        hashFile(file, file.filename(), opt);
      else if (fs::is_directory(file))
        hashDirectory(file, opt);
      else {
        ui.print(MessageTypes::bad, "ERROR", std::format("Not found: {}", pathToUtf8(file)));
        return 1;
      }
    }

    // Save hash
    else if (args.size() == 2 && (args[0] == "--save" || args[0] == "-s")) {
      fs::path file = utf8ToPath(args[1]);
      opt.save = true;

      if (!fs::exists(file)) {
        ui.print(MessageTypes::bad, "ERROR", std::format("Not found: {}", pathToUtf8(file)));
        return 1;
      } else {
        std::cout << "Saving...\n";
        {
          std::ofstream clear(opt.hashFile);
        }

        if (fs::is_regular_file(file)) {
          hashFile(file, file.filename(), opt);
          ui.print(MessageTypes::good, "SUCCESS", std::format("Hashes saved to {}.", pathToUtf8(opt.hashFile)));
        } else if (fs::is_directory(file)) {
          auto time = measure( [&file, &opt]() {
            hashDirectory(file, opt);
          });
          ui.print(MessageTypes::good, "SUCCESS", std::format("Hashes saved to {} in {} ms.", pathToUtf8(opt.hashFile), time));
        }
      }
    }

    // Compare hash of directory
    else if (args.size() == 2 && (args[0] == "--compare" || args[0] == "-c")) {
      fs::path file = utf8ToPath(args[1]);

      if (!fs::exists(opt.hashFile)) {
        ui.print(MessageTypes::bad, "ERROR", std::format("{} not found!", pathToUtf8(opt.hashFile)));
        return 1;
      } else if (!fs::exists(file)) {
        ui.print(MessageTypes::bad, "ERROR", std::format("Not found: {}", pathToUtf8(file)));
        return 1;
      } else {
        std::cout << "Comparing...\n";
        auto time = measure( [&file, &opt]() { compDirectory(file, opt); });

        if (g_invalidHashCount == 0) {
          ui.print( MessageTypes::good, "SUCCESS", std::format("All files verified in {} ms.", time));
        } else {
          ui.print(MessageTypes::bad, "WARNING", std::format("{} issue(s) found in {} ms.", g_invalidHashCount.load(), time));
          return 1;
        }
      }
    }

    else {
      std::cout << "Unknown command. Run 'verifysn --help' for usage.\n";
      return 1;
    }

  } catch (const std::exception& e) {
    ui.print(MessageTypes::bad, "ERROR", e.what());
    return 1;
  }

  return 0;
}