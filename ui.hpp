#pragma once
#include <iostream>
#include <mutex>
#include <string>
#include "rang.hpp"

const std::string_view version = "v1.2";

enum MessageTypes : uint8_t {
    normal,
    invalid,
    warning,
    success,
    ok,
    changed,
    notFound
};

class UI {
private:
    mutable std::mutex ui_mtx;
    void printLine(rang::fg color, const std::string& tag, const std::string& a, const std::string& b) const {
        std::lock_guard<std::mutex> lock(ui_mtx);
        std::cout << color << "[" << tag << "] " << rang::style::reset
                  << a << "  " << b << "\n";
    }

public:
    void setElement(const MessageTypes& type, const std::string& hash, const std::string filename) const {
        switch (type) {
            case MessageTypes::normal:  printLine(rang::fg::cyan,    "HASH",    hash, filename); break;
            case MessageTypes::invalid: printLine(rang::fg::red,     "INVALID", hash, filename); break;
            case MessageTypes::warning: printLine(rang::fg::yellow,  "WARNING", "",   filename); break;
            case MessageTypes::success: printLine(rang::fg::green,   "SUCCESS", "",   filename); break;
            case MessageTypes::ok:      printLine(rang::fg::green,   "OK",      "",   filename); break;
            case MessageTypes::changed: printLine(rang::fg::red,     "CHANGED", "",   filename); break;
            case MessageTypes::notFound:  printLine(rang::fg::red,   "NOT FOUND", "", filename); break;
        }
    }

    void usage() const {
        std::cout << rang::fg::yellow << "VerifySN " << version << rang::style::reset << " by d06i\n"
                  << "Usage: program.exe [--output file] [options] filepath\n"
                  << "  --save    or -s : save hashes\n"
                  << "  --compare or -c : compare hashes\n"
                  << "  --list    or -l : list saved hashes\n"
                  << "  --output  or -o : custom hash file path (default: hash.txt)\n"
                  << "  --list-all or -la : list all files during compare\n";
    }

    void infos(const std::string& str1) const {
        std::lock_guard<std::mutex> lock(ui_mtx);
        std::cout << rang::fg::blue << "[INFO] " << rang::style::reset
                  << str1 << "\n";
    }
};