// The game's level table and the levels a player has reached: logic only, with no game memory in it, so it can be tested on
// its own. The callers read the table from the game (TMapSequencer) and the saves from disk.
#pragma once
#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

namespace levels {

inline std::string Lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return s;
}

// One entry of the disc's mission list (gameinfo\missionlist.txt), as TMapSequencer holds it: the map's name, whether
// it's one of the specials (the arenas and Buffy History 101) rather than a level of the story, how many secrets the
// level has (0: none, or the line doesn't say), and the level's name for the menus (what Level Select and Load Game list).
struct Entry {
    std::string map;
    bool special = false;
    int secrets = 0;
    std::string name;
};

// The secrets a level has, from the parameters its line of the mission list gives (TMapSequencer keeps them as one string
// of words, "nocopydialog:1 AbilityLevel:1 secretcount:2 introtext=..."): the number after "secretcount:". 0 when the
// parameters don't have it (the line of HUB04 doesn't) or what follows isn't a number.
inline int SecretCount(const std::string& params) {
    static const std::string key = "secretcount:";
    const std::string lower = Lower(params);
    for (size_t at = lower.find(key); at != std::string::npos; at = lower.find(key, at + 1)) {
        if (at > 0 && !std::isspace(static_cast<unsigned char>(lower[at - 1]))) continue;  // the end of another word
        size_t i = at + key.size();
        int n = 0;
        const size_t first = i;
        while (i < lower.size() && std::isdigit(static_cast<unsigned char>(lower[i])) && n < 1000) n = n * 10 + (lower[i++] - '0');
        return i > first ? n : 0;
    }
    return 0;
}

// the secrets of every level of the table, and the number of levels that have any
inline int TotalSecrets(const std::vector<Entry>& table, size_t* levels_with = nullptr) {
    int total = 0;
    size_t with = 0;
    for (const Entry& e : table) {
        total += e.secrets;
        if (e.secrets > 0) with++;
    }
    if (levels_with) *levels_with = with;
    return total;
}

// A session file (.ses, 131,748 bytes) is a 0x24 byte header (version 0x00010013, 64 slots, the time played, the difficulty
// and a signature), 64 records of 0x3A bytes, and 64 blobs of 0x7D0. A record is a visited byte, a variant byte and the map's
// name, 0 ended in 56 bytes. The game keeps the same header and records in memory as its TSession.
constexpr uint32_t kSesVersion = 0x00010013;
constexpr size_t kSesHeader = 0x24, kSesRecord = 0x3A, kSesSlots = 64, kSesName = kSesRecord - 2;

// the maps (lower case) of the records marked visited, in the file's order; none when the data isn't a session
inline std::vector<std::string> VisitedMaps(const uint8_t* data, size_t size) {
    std::vector<std::string> maps;
    uint32_t version = 0, slots = 0;
    if (size < kSesHeader + kSesSlots * kSesRecord) return maps;
    std::memcpy(&version, data, 4);
    std::memcpy(&slots, data + 4, 4);
    if (version != kSesVersion || slots != kSesSlots) return maps;
    for (size_t i = 0; i < kSesSlots; i++) {
        const uint8_t* rec = data + kSesHeader + i * kSesRecord;
        if (!rec[0]) continue;
        const char* name = reinterpret_cast<const char*>(rec + 2);
        maps.push_back(Lower(std::string(name, strnlen(name, kSesName))));
    }
    return maps;
}

// The levels Level Select lists, as indexes into the table, in the table's order: the story's levels (not the specials) that
// have been reached. The first level is always there.
inline std::vector<size_t> Reachable(const std::vector<Entry>& table, const std::function<bool(const std::string&)>& reached) {
    std::vector<size_t> list;
    for (size_t i = 0; i < table.size(); i++) {
        if (table[i].special) continue;
        if (list.empty() || reached(Lower(table[i].map))) list.push_back(i);
    }
    return list;
}

// Chapters run between the Library's gang meetings (the HUBnn entries). A hub opens the chapter after it, so chapter 1 is
// everything before HUB01, chapter 2 is HUB01 up to HUB02, and so on.
inline bool IsHub(const Entry& e) { return Lower(e.map).rfind("hub", 0) == 0; }

inline int Chapter(const std::vector<Entry>& table, size_t index) {
    int chapter = 1;
    for (size_t i = 0; i <= index && i < table.size(); i++)
        if (!table[i].special && IsHub(table[i])) chapter++;
    return chapter;
}

// The table entry a chapter is entered through: the hub before it, or for chapter 1 the story's second level (the first
// one's record is there from the start, so it can't show the session was played from the beginning). table.size() when
// there's no such entry, which no session has a record of, so a check on it fails.
inline size_t ChapterGate(const std::vector<Entry>& table, int chapter) {
    if (chapter <= 1) return table.size() > 1 ? 1 : table.size();
    int hubs = 0;
    for (size_t i = 0; i < table.size(); i++)
        if (!table[i].special && IsHub(table[i]) && ++hubs == chapter - 1) return i;
    return table.size();
}

// The number of chapters: one more than the hubs
inline int Chapters(const std::vector<Entry>& table) {
    int hubs = 0;
    for (const Entry& e : table)
        if (!e.special && IsHub(e)) hubs++;
    return hubs + 1;
}

// ---- the secrets in the two lists of levels (Extras > Level Select and Load Game's Select Checkpoint)
// A row of either list shows the level's name and, after it, the best number of its secrets ever found out of how many it
// has: "Spanish Mission, Canyon  1/1". The item's own text is never changed (the menus look the level up by it, to load a
// checkpoint and to pick its picture): only the text of the row that shows it.

// the level the list's item text names: the first entry whose menu name is the same without regard to case, as the game's own
// lookups pick it (TMenuLoadSession::OnCommand and Render); table.size() when none is
inline size_t FindByName(const std::vector<Entry>& table, const std::string& name) {
    const std::string want = Lower(name);
    for (size_t i = 0; i < table.size(); i++)
        if (Lower(table[i].name) == want) return i;
    return table.size();
}

// "1/1": the best found out of the total. Found over the total is shown as it is (three levels' paks have one more counter than
// the list says). Empty when the level has no secrets, or the list doesn't say how many: no count is shown.
inline std::string SecretsText(int found, int total) {
    if (total <= 0) return {};
    return std::to_string(found < 0 ? 0 : found) + "/" + std::to_string(total);
}

// The text of a row: the level's name, two spaces and the count. The count is never what gets cut: when the whole doesn't fit
// in max_width (width(text) is how wide the row's font draws it, in the row's units; a row that can show the text at several
// widths gives the widest), the name is shortened, as the game's own fitting does, with "..." at the end. A level without a
// count keeps its name as it is (the row's own fitting deals with it). If not even the count fits next to the dots, the dots
// and the count are what is left.
inline std::string Label(const std::string& name, int found, int total, int max_width, const std::function<int(const std::string&)>& width) {
    const std::string count = SecretsText(found, total);
    if (count.empty()) return name;
    std::string base = name;
    while (!base.empty() && base.back() == ' ') base.pop_back();
    const std::string tail = "  " + count;
    if (width(base + tail) <= max_width) return base + tail;
    for (size_t keep = base.size(); keep-- > 0;) {
        std::string cut = base.substr(0, keep);
        while (!cut.empty() && cut.back() == ' ') cut.pop_back();
        const std::string label = cut + "..." + tail;
        if (width(label) <= max_width) return label;
    }
    return "..." + tail;
}

}  // namespace levels
