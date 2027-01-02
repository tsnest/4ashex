#pragma once
// Restores shader names: the archive stores CRC32 (zlib) of each name.
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <unordered_map>

using NameTable = std::unordered_map<uint32_t, std::string>;

inline uint32_t Crc32(const std::string& s) {
    uint32_t crc = 0xffffffffu;
    for (unsigned char c : s) {
        crc ^= c;
        for (int i = 0; i < 8; ++i) {
            crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
        }
    }
    return ~crc;
}

// One name per line. Empty lines and lines starting with '#' are skipped.
inline NameTable LoadNames(const std::filesystem::path& path) {
    NameTable names;
    std::ifstream file(path);
    std::string line;
    bool first = true;
    while (std::getline(file, line)) {
        if (first && line.compare(0, 3, "\xEF\xBB\xBF") == 0) {   // UTF-8 BOM
            line.erase(0, 3);
        }
        first = false;

        const size_t begin = line.find_first_not_of(" \t\r");
        if (begin == std::string::npos || line[begin] == '#') {
            continue;
        }
        line = line.substr(begin, line.find_last_not_of(" \t\r") - begin + 1);

        const auto added = names.emplace(Crc32(line), line);
        if (!added.second && added.first->second != line) {
            std::cerr << "Same CRC32 for \"" << added.first->second << "\" and \"" << line << "\", keeping the first" << std::endl;
        }
    }
    return names;
}

// Replaces characters that are not allowed in Windows file names.
inline std::string SafeFileName(std::string name) {
    for (char& c : name) {
        if (static_cast<unsigned char>(c) < 32 || std::string("\\/:*?\"<>|").find(c) != std::string::npos) {
            c = '_';
        }
    }
    return name;
}
