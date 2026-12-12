#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>
#include <chrono>
#include <algorithm>
#include <unordered_map>
#include <format>
#include <execution>
#include <optional>
#include <charconv>

#define XXH_INLINE_ALL
#include "xxhash.h"

#include "ui.hpp"

namespace fs = std::filesystem;

using HashMap = std::unordered_map<std::string, uint64_t>;

// You can change file part numbers. But hash also changes.
constexpr uint64_t max_part_number     = 16;
constexpr uint64_t part_size           = 4 * 1024;
constexpr uint64_t full_hash_threshold = 64 * 1024;

std::atomic<uint64_t> g_invalidHashCount = 0, g_fileCount = 0;

UI ui;

// Hash file path
fs::path hashFilePath = "hash.txt";

// Measure elapsed time in function
template <typename F>
uint64_t measure(const std::string& funcName, F&& func) {
  auto start = std::chrono::high_resolution_clock::now();
  func();
  auto end  = std::chrono::high_resolution_clock::now();
  auto time = std::chrono::duration_cast<std::chrono::milliseconds>(end - start).count();
  return time;
}

std::string toHex( uint64_t hash ){
    return std::format("{:016X}", hash);
}

std::optional<uint64_t> fromHex ( std::string_view hex ){
    if (hex.empty())
        return std::nullopt;

    uint64_t val = 0;
    auto [ ptr, ec ] = std::from_chars( hex.data() , hex.data() + hex.size(), val, 16 );

    if ( ec != std::errc() || ptr != hex.data() + hex.size() )
        return std::nullopt;

    return val;
}

//  Get hash of file.
uint64_t getHash(const fs::path &filename)
{

    std::ifstream file(filename, std::ios::binary);

    if (!file.is_open())
        throw std::runtime_error("Cannot open file: " + filename.string());

    uintmax_t filesize = fs::file_size(filename);

    std::vector<uint8_t> file_hash;

    // filesize < 64KB ? hash(allFile) : hash(samples)
    if (filesize <= full_hash_threshold) {
        file_hash.resize(filesize);
        file.read(reinterpret_cast<char *>(file_hash.data()), filesize);
    }
    else {

        uint64_t interval = filesize / max_part_number;
        file_hash.resize(part_size * (max_part_number + 1), 0);

        for (size_t i = 0; i < max_part_number; i++) {
            uint64_t curr_offset = i * interval;
            file.seekg(curr_offset);

            uint64_t read_size = std::min(part_size, filesize - curr_offset);
            file.read(reinterpret_cast<char *>(file_hash.data() + i * part_size), read_size);
        }

        // Always read the last part_size bytes to catch EOF modifications
        file.seekg(filesize - std::min(part_size, filesize));
        file.read(reinterpret_cast<char *>(file_hash.data() + max_part_number * part_size), std::min(part_size, filesize));
    }

    file.close();

    return XXH3_64bits_withSeed(file_hash.data(), file_hash.size(), filesize);
}

// Get hash and add to file
void hashFile(const fs::path &filename, bool save = false)
{

    uint64_t hash = 0;
    try {
        hash = getHash(filename);
    }
    catch (const std::exception &e) {
        ui.setElement(MessageTypes::bad, "ERROR", e.what());
        return;
    }

    if (save)
    {
        static std::mutex file_mtx;
        std::lock_guard<std::mutex> lock(file_mtx);

        std::ofstream hashes(hashFilePath, std::ios::app);

        if (!hashes.is_open())
        {
            ui.setElement(MessageTypes::bad, "ERROR", "Failed to open " + hashFilePath.string());
            return;
        }

        hashes << toHex(hash) << " " << filename.string() << "\n";
    }
    else
    {
        ui.setElement(MessageTypes::info, "HASH", toHex(hash), filename.string());
    }
}

// Get calculated hashes from hashFilePath to memory.
HashMap loadHash() {

    HashMap hashmap{};

    std::ifstream hashesFile(hashFilePath);

    if (!hashesFile.is_open()) {
        ui.setElement(MessageTypes::bad, "ERROR", hashFilePath.string() + " not found!");
        return {};
    }

    std::string tempHash, tempFilename, line;

    while (std::getline(hashesFile, line)) {
        std::istringstream ss(line);
        ss >> tempHash;
        std::getline(ss >> std::ws, tempFilename);

        if ( auto hex = fromHex(tempHash) )
            hashmap[tempFilename] = *hex;
        else
            ui.setElement(MessageTypes::bad, "ERROR", "Invalid hash in file: " + tempHash);
    }

    return hashmap;
}

void compare(const fs::path &filename, const HashMap &hashmap, bool listAll = false)
{

    uint64_t hash = 0;
    try
    {
        hash = getHash(filename);
    }
    catch (const std::exception &e)
    {
        g_invalidHashCount++;
        ui.setElement(MessageTypes::bad, "ERROR", e.what());
        return;
    }

    auto it = hashmap.find(filename.string());

    if (it == hashmap.end())
    {
        g_invalidHashCount++;
        ui.setElement(MessageTypes::bad, "EXTRA", filename.string());
    }
    else if (it->second != hash)
    {
        g_invalidHashCount++;
        ui.setElement(MessageTypes::bad, "MODIFIED", filename.string());
    }
    else if (listAll)
        ui.setElement(MessageTypes::good, "OK", filename.string());
}

// Get hash of directory.
void hashDirectory(const fs::path& path, bool saveHash = false) {

    std::vector<fs::path> paths;

    for (const auto& files : fs::recursive_directory_iterator(path))
        if (files.is_regular_file()) {
            g_fileCount++;
            paths.push_back(files);
        }

    std::for_each(std::execution::par, paths.begin(), paths.end(),
        [saveHash](const auto& file) { hashFile(file, saveHash); }
    );

    ui.infos("Number of files: " + std::to_string(g_fileCount));
}

//  Compare hash of directory with parallel
void compDirectory(const fs::path &path, bool listAll = false)
{

    const auto hashmap = loadHash();
    std::vector<fs::path> paths;

    for (const auto &files : fs::recursive_directory_iterator(path))
        if (files.is_regular_file())
            paths.push_back(files);

    std::for_each(std::execution::par, paths.begin(), paths.end(),
            [&hashmap, listAll] (const auto &file){
                compare(file, hashmap, listAll);
            }
        );

    // Check for files saved in hash.txt that no longer exist on disk
    for (const auto &[savedPath, hash] : hashmap)
    {
        if (!fs::exists(savedPath))
        {
            g_invalidHashCount++;
            ui.setElement(MessageTypes::bad, "NOT FOUND", savedPath);
        }
    }
}

// List saved hashes from hashFilePath
void listHashes() {

    if (!fs::exists(hashFilePath)) {
        ui.setElement(MessageTypes::bad, "ERROR", hashFilePath.string() + " not found!");
        return;
    }

    std::ifstream hashesFile(hashFilePath);

    if (!hashesFile.is_open()) {
        ui.setElement(MessageTypes::bad, "ERROR", "Failed to open " + hashFilePath.string());
        return;
    }

    std::string line;
    while (std::getline(hashesFile, line)) {
        std::istringstream ss(line);
        std::string hash, filename;
        ss >> hash;
        std::getline(ss >> std::ws, filename);
        ui.setElement(MessageTypes::info, "HASH", hash, filename);
    }
}

int main(int argc, const char *argv[]) {

  auto l_time = 0;
  bool listAllFiles = false;

  try {

      std::vector<std::string> args;
      for (int i = 1; i < argc; i++) {
          std::string a = argv[i];
          if ((a == "--output" || a == "-o") && i + 1 < argc)
              hashFilePath = argv[++i];
            else if (a == "--list-all" || a == "-la")
              listAllFiles = true;
            else
              args.push_back(a);
      }

      if (args.empty() || args[0] == "--help" || args[0] == "-h") {
            ui.usage();
            return 0;
      }

      // List saved hashes
      if (args.size() == 1 && (args[0] == "--list" || args[0] == "-l")) {
          listHashes();
          return 0;
      }

      // List a hash file or directory
      if (args.size() == 1) {
          fs::path file = args[0];
          if (fs::is_regular_file(file))
              hashFile(file);
          else if (fs::is_directory(file))
              hashDirectory(file, false);
          else
              ui.setElement(MessageTypes::bad, "ERROR", "Not found: " + file.string());
      }

      // Save hash
      else if (args.size() == 2 && (args[0] == "--save" || args[0] == "-s")) {
          fs::path file = args[1];

          if (!fs::exists(file))
              ui.setElement(MessageTypes::bad, "ERROR", "Not found: " + file.string());
          else {
              std::cout << "Saving...\n";
              { std::ofstream clear(hashFilePath); }

              if (fs::is_regular_file(file)) {
                  hashFile(file, true);
                  ui.setElement(MessageTypes::good, "SUCCESS", "Hashes saved to " + hashFilePath.string() + ".");
              }
              else if (fs::is_directory(file)) {
                  auto time = measure("Elapsed time", [&file]() { hashDirectory(file, true); });
                  ui.setElement(MessageTypes::good, "SUCCESS", "Hashes saved to " + hashFilePath.string() + " in " + std::to_string(time) + " ms.");
              }
          }
      }

      // Compare hash of directory
      else if (args.size() == 2 && (args[0] == "--compare" || args[0] == "-c")) {
          fs::path file = args[1];

          if (!fs::exists(hashFilePath))
              ui.setElement(MessageTypes::bad, "ERROR", hashFilePath.string() + " not found!");
          else if (!fs::exists(file))
              ui.setElement(MessageTypes::bad, "ERROR", "Not found: " + file.string());

          else {
              std::cout << "Comparing...\n";
              auto time = measure("Elapsed time", [&file, listAllFiles]() { compDirectory(file, listAllFiles ); });
              l_time = time;

              if (g_invalidHashCount == 0)
                  ui.setElement(MessageTypes::good, "SUCCESS", "All files compared in " + std::to_string(time) + " ms.");
              else
                  ui.setElement(MessageTypes::bad, "WARNING", std::to_string(g_invalidHashCount) + " invalid hashes in " + std::to_string(time) + " ms.");
          }
      }

      else
          std::cout << "Command not found! \n";

  } catch (const std::exception &e) {
      ui.setElement(MessageTypes::bad, "Warning!", e.what());
  }

  return 0;
}