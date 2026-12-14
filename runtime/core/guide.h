#pragma once
// A game's guide, for the in-game menu's Guide page: the text of one guide.md read into parts, with no window, no fonts and no settings (so
// tools/checks/guide_check.cpp checks it anywhere). The guide is the player's or the game's own, never the SDK's: this reads whatever file is
// there and keeps no text of its own.
//
// The file is a strict subset of Markdown (what Wayfarer's guide.md is):
//   - front matter between two `---` lines at the very top: `key: value` lines, of which title, author, version, source and updated are read
//   - # ## ### headings; paragraphs (a blank line between them, wrapped lines joined with a space); `- ` list items; `>` boxes (consecutive
//     `>` lines: paragraphs, `- ` items, and a first line that is only **Title**); **bold** inline
//   - anything else (#### and deeper, links, tables, images, HTML, *italic*, code) is plain text, never an error
// CRLF, a lone CR and a byte order mark are read as plain line ends and nothing.
//
// A part is what the reader shows at once: each heading's own text (up to the next heading of any level) is a part titled by that heading, and
// the text before the first heading is a part titled by the front matter's title (else "Introduction"). A heading with no text, or with only
// the facts box, is not a part; the contents still list it and picking it goes to its first part. The facts box is the first box in a ##
// heading's own text; it is kept apart (Heading::facts) and not drawn with the part.
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace guide {

struct Span {
    std::string text;
    bool bold = false;
};
using Spans = std::vector<Span>;

struct Block {
    enum class Kind : uint8_t { Paragraph, Bullet, Box };
    Kind kind = Kind::Paragraph;
    Spans spans;               // Paragraph, Bullet
    std::string title;         // Box: its **Title** first line, as plain text; empty for none
    std::vector<Block> items;  // Box: Paragraph and Bullet blocks
};

struct Heading {
    int level = 1;  // 1 to 3
    std::string title;
    int part = -1;        // the part its own text makes; -1 for none
    int first_part = -1;  // where picking it goes: its own part, else the first part after it
    bool has_facts = false;
    Block facts;  // ## only: the facts box
};

struct Part {
    std::string title;
    int heading = -1;  // the heading it belongs to (an index of Doc::headings); -1 for the text before the first heading
    int level = 0;     // that heading's level; 0 for the text before the first heading
    int section = -1;  // the ## heading it falls under (its own, or the one above a ###); -1 for none
    std::vector<Block> blocks;
    std::string path;     // the headings above it and its own, as slugs joined by '/' ("walkthrough/salt-cellar/wren"); "_intro" for the first text
    int occurrence = 1;   // 1 for the first part with this path, 2 for the next, ...
};

// a line of the contents: a heading, or the text before the first heading (heading -1, level 0)
struct Entry {
    int heading = -1;
    int level = 0;
    std::string title;
    int part = -1;  // where picking it goes
};

struct Doc {
    std::string title, author, version, source, updated;  // the front matter
    std::vector<Heading> headings;
    std::vector<Part> parts;
    std::vector<Entry> toc;

    // "title · by author · version · updated · source", the fields there are; empty for none
    std::string Credit() const;
    // the parts of the ## section part `p` is in, as [first, last]: the run of consecutive parts that fall under the same ## (or under none)
    std::pair<int, int> Section(int p) const;
    // the upper case "LEVEL › PART" of the page's header: the part's ## and its own title; the ## alone for a ##'s own text; the title alone with no ##
    std::string Crumb(int p) const;
    // the name of a part as the "next" lines show it, in the guide's own capitals: "<## title> – <part title>" (an en dash) for a ### part, else the part's own title
    std::string PartName(int p) const;
    // the name of what the right panel is about: the ## heading, or the part's title when there is none
    std::string SectionTitle(int p) const;
    // the facts box of the ## the part falls under, or null
    const Block* Facts(int p) const;
};

// text into a guide (never fails; an empty file gives no parts)
Doc Parse(const std::string& text);
// the same, but read from a file: null for a file that is missing, unreadable or has no parts
std::shared_ptr<const Doc> Load(const std::filesystem::path& file);
// upper case for the page's own headings: ASCII and the Latin-1 letters, the rest as it is
std::string Upper(const std::string& s);
// "Wren's Gate" to "wren-s-gate"
std::string Slug(const std::string& title);

// ---- where the guide is, and the guide the game has ----

// the files a game looks in, first one wins: the data folder's own `guide/guide.md` (the player's), then the folder beside the executable,
// then the app's resources (Mac: Contents/Resources/guide/guide.md, as the achievements' pictures are)
std::vector<std::filesystem::path> Candidates(const std::filesystem::path& data_dir, const std::filesystem::path& exe_dir);
// the first of the files that has a guide with at least one part; null for none
std::shared_ptr<const Doc> LoadFirst(const std::vector<std::filesystem::path>& files);
// the data folder's `guide/place.txt`
std::filesystem::path PlaceFile(const std::filesystem::path& data_dir);
// the guide the game has: found once at start (Locate), asked by the settings list (a setting for the guide is there only with one) and the menu
void Locate(const std::filesystem::path& data_dir, const std::filesystem::path& exe_dir);
void SetCurrent(std::shared_ptr<const Doc> doc);  // for the checks
std::shared_ptr<const Doc> Current();

// ---- your place ----

// where the player stopped: a part by its heading path (and which of the parts that share it), and the first block showing in it
struct Place {
    std::string path;
    int occurrence = 1;
    int block = 0;
};
Place PlaceOf(const Doc& doc, int part, int block);
// the part a place names, or -1 when this guide has no such part (the guide changed since, or the place was never written)
int PartOf(const Doc& doc, const Place& place);
std::string FormatPlace(const Place& place);  // "part=...\noccurrence=...\nblock=...\n"
bool ParsePlace(const std::string& text, Place& place);

// a small text file: read whole (empty for one that is missing), or written in one piece with its folder made (false when it could not be)
std::string ReadText(const std::filesystem::path& file);
bool WriteText(const std::filesystem::path& file, const std::string& text);

}  // namespace guide
