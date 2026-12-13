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

using HashMap    = std::unordered_map<std::string, uint64_t>;
using ByteBuffer = std::vector<uint8_t>;

// You can change file part numbers. But hash also changes.
constexpr uint64_t max_part_number = 16;
constexpr uint64_t part_size = 4 * 1024;
constexpr uint64_t full_hash_threshold = 64 * 1024;

std::atomic<uint64_t> g_invalidHashCount = 0, g_fileCount = 0;

struct Options {
  fs::path hashFile = "hash.txt";
  bool listAll = false;
  bool save = false;
  uint32_t thread =  std::clamp( std::thread::hardware_concurrency(), 1u, 8u );
};

UI ui;

// Measure elapsed time in function
template <typename F>
uint64_t measure(const std::string& funcName, F&& func) {
  auto start = std::chrono::high_resolution_clock::now();
  func();
  auto end = std::chrono::high_resolution_clock::now();
  auto time = std::chrono::duration_cast<std::chrono::milliseconds>(end - start).count();
  return time;
}

std::string toHex(uint64_t hash) {
  return std::format("{:016X}", hash);
}

std::optional<uint64_t> fromHex(std::string_view hex) {
  if (hex.empty())
    return std::nullopt;

  uint64_t val = 0;
  auto [ptr, ec] = std::from_chars(hex.data(), hex.data() + hex.size(), val, 16);

  if (ec != std::errc() || ptr != hex.data() + hex.size())
    return std::nullopt;

  return val;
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
uint64_t getHash(const fs::path& filename, ByteBuffer& buffer) {
  std::ifstream file(filename, std::ios::binary);

  if (!file.is_open())
    throw std::runtime_error(std::format("Cannot open file: {}", pathToUtf8(filename)));

  uintmax_t filesize = fs::file_size(filename);

  // filesize < 64KB ? hash(allFile) : hash(samples)
  if (filesize <= full_hash_threshold) {
    buffer.resize(filesize);
    file.read(reinterpret_cast<char*>(buffer.data()), filesize);
  } else {
    uint64_t interval = filesize / max_part_number;
    buffer.assign(part_size * (max_part_number + 1), 0);

    for (size_t i = 0; i < max_part_number; i++) {
      uint64_t curr_offset = i * interval;
      file.seekg(curr_offset);

      uint64_t read_size = std::min(part_size, filesize - curr_offset);
      file.read(reinterpret_cast<char*>(buffer.data() + i * part_size), read_size);
    }

    // Always read the last part_size bytes to catch EOF modifications
    file.seekg(filesize - std::min(part_size, filesize));
    file.read(
        reinterpret_cast<char*>(buffer.data() + max_part_number * part_size),
        std::min(part_size, filesize));
  }

  file.close();

  return XXH3_64bits_withSeed(buffer.data(), buffer.size(), filesize);
}

// Get hash and add to file
void hashFile(const fs::path& filename, const fs::path& relativePath, const Options& opt) {
  uint64_t hash = 0;
  ByteBuffer buf;
  try {
    hash = getHash(filename, buf);
  } catch (const std::exception& e) {
    ui.setElement(MessageTypes::bad, "ERROR", e.what());
    return;
  }

  if (opt.save) {
    std::ofstream hashes(opt.hashFile, std::ios::binary);

    if (!hashes.is_open()) {
      ui.setElement(MessageTypes::bad, "ERROR", std::format("Failed to open {}", pathToUtf8(opt.hashFile)));
      return;
    }

    hashes << toHex(hash) << " " << pathToUtf8(relativePath) << "\n";
  } else {
    ui.setElement(MessageTypes::info, "HASH", toHex(hash), pathToUtf8(relativePath));
  }
}

// Get calculated hashes from hashFile to memory.
HashMap loadHash(const fs::path& hashFile) {
  HashMap hashmap{};

  std::ifstream hashesFile(hashFile);

  if (!hashesFile.is_open()) {
    ui.setElement(MessageTypes::bad, "ERROR", std::format("{} not found!", pathToUtf8(hashFile)));
    return {};
  }

  std::string line;

  while (std::getline(hashesFile, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line.empty() || line[0] == '#') continue;

    size_t sp = line.find(' ');
    if (sp == std::string::npos) continue;

    std::string_view tempHash(line.data(), sp);
    std::string tempFilename = line.substr(sp + 1);

    if (auto hex = fromHex(tempHash))
      hashmap[tempFilename] = *hex;
    else
      ui.setElement(MessageTypes::bad, "ERROR",
                    std::format("Invalid hash in file: {}", tempHash));
  }

  return hashmap;
}

void compare(const fs::path& filename, const fs::path& rootPath, const HashMap& hashmap, const Options& opt, ByteBuffer& buffer) {
  uint64_t hash = 0;
  try {
    hash = getHash(filename, buffer);
  } catch (const std::exception& e) {
    g_invalidHashCount++;
    ui.setElement(MessageTypes::bad, "ERROR", e.what());
    return;
  }

  const auto utf8_filename = pathToUtf8( fs::relative(filename, rootPath) );
  auto it = hashmap.find(utf8_filename);

  if (it == hashmap.end()) {
    g_invalidHashCount++;
    ui.setElement(MessageTypes::bad, "EXTRA", utf8_filename);
  } else if (it->second != hash) {
    g_invalidHashCount++;
    ui.setElement(MessageTypes::bad, "MODIFIED", utf8_filename);
  } else if (opt.listAll)
    ui.setElement(MessageTypes::good, "OK", utf8_filename);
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

  BS::thread_pool pool(opt.thread);
  pool.detach_blocks<size_t>( 0, paths.size(), [&](size_t start, size_t end) {
    ByteBuffer buf;

    for ( size_t i = start; i < end; i++ )
      try {
        results[i] = getHash( paths[i], buf );
      }
      catch(const std::exception& e) {
        ui.setElement( MessageTypes::bad, "ERROR", e.what() );
      }

  }
  );
  pool.wait();

  if (opt.save) {
    std::ofstream hashes(opt.hashFile, std::ios::binary);
    if (!hashes.is_open()) {
      ui.setElement(MessageTypes::bad, "ERROR", std::format("Failed to open {}", pathToUtf8(opt.hashFile)));
      return;
    }
    for (size_t i = 0; i < paths.size(); ++i) {
      if (!results[i]) continue;
      hashes << toHex(*results[i]) << " " << pathToUtf8(fs::relative(paths[i], path)) << "\n";
    }
  } else {
    for (size_t i = 0; i < paths.size(); ++i) {
      if (!results[i]) continue;
      ui.setElement(MessageTypes::info, "HASH", toHex(*results[i]), pathToUtf8(fs::relative(paths[i], path)));
    }
  }

  ui.infos(std::format("Number of files: {}", g_fileCount.load()));
}

//  Compare hash of directory with parallel
void compDirectory(const fs::path& path, const Options& opt) {
  const auto hashmap = loadHash(opt.hashFile);
  std::vector<fs::path> paths;

  for (const auto& files : fs::recursive_directory_iterator(path)) {
    if (!files.is_regular_file()) continue;

    std::error_code ec;
    if (fs::equivalent(files.path(), opt.hashFile, ec) && !ec) continue;

    paths.push_back(files);
  }

  BS::thread_pool pool(opt.thread);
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
      ui.setElement(MessageTypes::bad, "NOT FOUND", savedPath);
    }
  }
}

// List saved hashes from hashFile
void listHashes(const fs::path& hashFile) {
  if (!fs::exists(hashFile)) {
    ui.setElement(MessageTypes::bad, "ERROR",
                  std::format("{} not found!", pathToUtf8(hashFile)));
    return;
  }

  std::ifstream hashesFile(hashFile);

  if (!hashesFile.is_open()) {
    ui.setElement(MessageTypes::bad, "ERROR",
                  std::format("Failed to open {}", pathToUtf8(hashFile)));
    return;
  }

  std::string line;
  while (std::getline(hashesFile, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line.empty() || line[0] == '#') continue;

    size_t sp = line.find(' ');
    if (sp == std::string::npos) continue;

    ui.setElement(MessageTypes::info, "HASH", line.substr(0, sp), line.substr(sp + 1));
  }
}

int main(int argc, const char* argv[]) {

  Options opt;

  try {
    std::vector<std::string> args;
    for (int i = 1; i < argc; i++) {
      std::string a = argv[i];
      if ((a == "--output" || a == "-o") && i + 1 < argc)
        opt.hashFile = utf8ToPath(argv[++i]);
      else if (a == "--list-all" || a == "-la")
        opt.listAll = true;
      else
        args.push_back(a);
    }

    if (args.empty() || args[0] == "--help" || args[0] == "-h") {
      ui.usage();
      return 0;
    }

    // List saved hashes
    if (args.size() == 1 && (args[0] == "--list" || args[0] == "-l")) {
      listHashes(opt.hashFile);
      return 0;
    }

    // List a hash file or directory
    if (args.size() == 1) {
      fs::path file = utf8ToPath(args[0]);
      if (fs::is_regular_file(file))
        hashFile(file, file.filename(), opt);
      else if (fs::is_directory(file))
        hashDirectory(file, opt);
      else
        ui.setElement(MessageTypes::bad, "ERROR",
                      std::format("Not found: {}", pathToUtf8(file)));
    }

    // Save hash
    else if (args.size() == 2 && (args[0] == "--save" || args[0] == "-s")) {
      fs::path file = utf8ToPath(args[1]);
      opt.save = true;

      if (!fs::exists(file))
        ui.setElement(MessageTypes::bad, "ERROR", std::format("Not found: {}", pathToUtf8(file)));
      else {
        std::cout << "Saving...\n";
        {
          std::ofstream clear(opt.hashFile);
        }

        if (fs::is_regular_file(file)) {
          hashFile(file, file.filename(), opt);
          ui.setElement(MessageTypes::good, "SUCCESS",
                        std::format("Hashes saved to {}.", pathToUtf8(opt.hashFile)));
        } else if (fs::is_directory(file)) {
          auto time = measure("Elapsed time", [&file, &opt]() {
            hashDirectory(file, opt);
          });
          ui.setElement(MessageTypes::good, "SUCCESS",
                        std::format("Hashes saved to {} in {} ms.", pathToUtf8(opt.hashFile), time));
        }
      }
    }

    // Compare hash of directory
    else if (args.size() == 2 && (args[0] == "--compare" || args[0] == "-c")) {
      fs::path file = utf8ToPath(args[1]);

      if (!fs::exists(opt.hashFile))
        ui.setElement(MessageTypes::bad, "ERROR",
                      std::format("{} not found!", pathToUtf8(opt.hashFile)));
      else if (!fs::exists(file))
        ui.setElement(MessageTypes::bad, "ERROR",
                      std::format("Not found: {}", pathToUtf8(file)));

      else {
        std::cout << "Comparing...\n";
        auto time = measure("Elapsed time",
                            [&file, &opt]() { compDirectory(file, opt); });

        if (g_invalidHashCount == 0)
          ui.setElement(
              MessageTypes::good, "SUCCESS",
              std::format("All files compared in {} ms.", time));
        else
          ui.setElement(MessageTypes::bad, "WARNING",
                        std::format("{} invalid hashes in {} ms.",
                                    g_invalidHashCount.load(), time));
      }
    }

    else
      std::cout << "Command not found! \n";

  } catch (const std::exception& e) {
    ui.setElement(MessageTypes::bad, "Warning!", e.what());
  }

  return 0;
}