// Reads the files tools/checks/split_expect.py writes (what the survey's split.py makes of each dumped vertex program): the program's words and
// v registers, then one line for each fact of its split. Used by tools/checks/split_check.cpp and tools/checks/hlsl_dump.cpp.
#pragma once
#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace splitexpect {

struct Expect {
    std::string name;
    std::vector<uint32_t> words;
    uint16_t regs = 0;
    std::vector<std::string> lines;  // the facts
};

inline bool Load(const std::filesystem::path& path, Expect& e) {
    std::ifstream f(path);
    if (!f) return false;
    e = {};
    e.name = path.stem().string();
    std::string line;
    while (std::getline(f, line)) {
        if (line.rfind("words ", 0) == 0) {
            std::istringstream is(line.substr(6));
            unsigned long long w;
            while (is >> w) e.words.push_back(uint32_t(w));
        } else if (line.rfind("regs ", 0) == 0) {
            e.regs = uint16_t(std::stoul(line.substr(5)));
        } else if (!line.empty()) {
            e.lines.push_back(line);
        }
    }
    return !e.words.empty();
}

// the .expect files of a folder, by name
inline std::vector<std::filesystem::path> Files(const std::string& dir) {
    std::vector<std::filesystem::path> r;
    std::error_code ec;
    for (const auto& d : std::filesystem::directory_iterator(dir, ec))
        if (d.path().extension() == ".expect") r.push_back(d.path());
    std::sort(r.begin(), r.end());
    return r;
}

}  // namespace splitexpect
