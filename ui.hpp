#pragma once
#include <iostream>
#include <mutex>
#include <string>
#include "rang.hpp"

constexpr std::string_view version = "v1.2.1";

enum MessageTypes : uint8_t {
    info, // cyan
    good, // green
    bad,  // red
    warn  // yellow
};

class UI {
private:
    mutable std::mutex ui_mtx;

public:
    void print(MessageTypes type, const std::string& tag, const std::string& message, const std::string& detail = "") const {
        rang::fg color;
        switch (type) {
            case MessageTypes::good: color = rang::fg::green;    break;
            case MessageTypes::bad:  color = rang::fg::red;      break;
            case MessageTypes::warn: color = rang::fg::yellow;   break;
            default:                 color = rang::fg::cyan;     break;
        }

        std::lock_guard<std::mutex> lock(ui_mtx);
        std::cout << color << "[" << tag << "] " << rang::style::reset << message;

        if (!detail.empty())
            std::cout << "  " << detail;

        std::cout << "\n";
    }

    void usage() const {
        std::cout << rang::fg::yellow << "VerifySN " << version << rang::style::reset << " by d06i\n"
                  << "Usage: verifysn [--output file] [options] filepath\n"
                  << "  --save     or -s  : save hashes\n"
                  << "  --compare  or -c  : compare hashes\n"
                  << "  --list     or -l  : list saved hashes\n"
                  << "  --output   or -o  : custom hash file path (default: hash.txt)\n"
                  << "  --list-all or -la : list all files during compare\n";
    }

    void info(const std::string_view str1) const {
        std::lock_guard<std::mutex> lock(ui_mtx);
        std::cout << rang::fg::blue << "[INFO] " << rang::style::reset << str1 << "\n";
    }
};