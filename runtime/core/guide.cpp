// A game's guide (core/guide.h).
#include "core/guide.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>
#include <system_error>

namespace guide {

namespace {

constexpr size_t kMaxFile = 16u << 20;  // a guide is text: a file past 16 MiB is not read

std::string Trim(const std::string& s) {
    const size_t a = s.find_first_not_of(" \t"), b = s.find_last_not_of(" \t");
    return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
}

std::string Lower(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = char(c + 32);
    return s;
}

// lines of the text, line ends of every kind taken as one, the byte order mark dropped
std::vector<std::string> Lines(const std::string& raw) {
    size_t at = raw.compare(0, 3, "\xEF\xBB\xBF") == 0 ? 3 : 0;
    std::vector<std::string> out;
    std::string line;
    for (; at < raw.size(); at++) {
        const char c = raw[at];
        if (c == '\r' || c == '\n') {
            if (c == '\r' && at + 1 < raw.size() && raw[at + 1] == '\n') at++;
            out.push_back(line);
            line.clear();
        } else {
            line += c == '\t' ? ' ' : c;
        }
    }
    if (!line.empty()) out.push_back(line);
    return out;
}

// **bold** runs: a pair of ** around something; a ** with no partner is a plain ** (italic's single * is plain too)
Spans ParseSpans(const std::string& text) {
    Spans out;
    auto add = [&](const std::string& t, bool bold) {
        if (t.empty()) return;
        if (!out.empty() && out.back().bold == bold) out.back().text += t;
        else out.push_back({t, bold});
    };
    size_t at = 0;
    while (at < text.size()) {
        const size_t open = text.find("**", at);
        if (open == std::string::npos) {
            add(text.substr(at), false);
            break;
        }
        const size_t close = text.find("**", open + 2);
        if (close == std::string::npos || close == open + 2) {  // no partner, or ****: the stars stay as they are
            add(text.substr(at, open + 2 - at), false);
            at = open + 2;
            continue;
        }
        add(text.substr(at, open - at), false);
        add(text.substr(open + 2, close - open - 2), true);
        at = close + 2;
    }
    return out;
}

std::string PlainOf(const std::string& text) {
    std::string out;
    for (const Span& s : ParseSpans(text)) out += s.text;
    return out;
}

// paragraphs and list items from lines, in order; a box is pushed in whole
class Flow {
public:
    void Line(const std::string& line) {  // a line with text, trimmed
        if (line.size() >= 2 && line[0] == '-' && line[1] == ' ') {
            Flush();
            kind_ = Block::Kind::Bullet;
            text_ = Trim(line.substr(2));
            started_ = true;
        } else if (started_) {
            text_ += " " + line;  // a wrapped line: it joins the one before
        } else {
            kind_ = Block::Kind::Paragraph;
            text_ = line;
            started_ = true;
        }
    }
    void Blank() { Flush(); }
    void Push(Block b) {
        Flush();
        out_.push_back(std::move(b));
    }
    std::vector<Block> Take() {
        Flush();
        std::vector<Block> r;
        r.swap(out_);
        return r;
    }

private:
    void Flush() {
        if (!started_) return;
        started_ = false;
        Block b;
        b.kind = kind_;
        b.spans = ParseSpans(text_);
        if (!b.spans.empty()) out_.push_back(std::move(b));
        text_.clear();
    }
    std::vector<Block> out_;
    Block::Kind kind_ = Block::Kind::Paragraph;
    std::string text_;
    bool started_ = false;
};

// the lines of a box (the `>` taken off) as a box
Block MakeBox(const std::vector<std::string>& lines) {
    Block box;
    box.kind = Block::Kind::Box;
    Flow flow;
    bool first = true;  // no line with text yet
    for (const std::string& raw : lines) {
        const std::string line = Trim(raw);
        if (line.empty()) {
            flow.Blank();
            continue;
        }
        // a first line that is only **Title** names the box
        if (first && line.size() > 4 && line.compare(0, 2, "**") == 0 && line.compare(line.size() - 2, 2, "**") == 0 &&
            line.find("**", 2) == line.size() - 2) {
            box.title = Trim(line.substr(2, line.size() - 4));
            first = false;
            continue;
        }
        first = false;
        flow.Line(line);
    }
    box.items = flow.Take();
    return box;
}

// a heading line: its level and title; false for a line that is not one (more than three #, no space after them, nothing after)
bool HeadingLine(const std::string& raw, int& level, std::string& title) {
    size_t at = 0;
    while (at < raw.size() && at < 3 && raw[at] == ' ') at++;
    size_t n = 0;
    while (at + n < raw.size() && raw[at + n] == '#') n++;
    if (n < 1 || n > 3 || at + n >= raw.size() || raw[at + n] != ' ') return false;
    std::string t = Trim(raw.substr(at + n));
    // a closing run of #, only when a space comes before it (or it is all there is): "Learning C#" keeps its #
    {
        size_t end = t.size();
        while (end > 0 && t[end - 1] == '#') end--;
        if (end < t.size() && (end == 0 || t[end - 1] == ' ' || t[end - 1] == '\t')) t = Trim(t.substr(0, end));
    }
    t = Trim(PlainOf(t));
    if (t.empty()) return false;
    level = int(n);
    title = t;
    return true;
}

bool BoxLine(const std::string& raw, std::string& inner) {
    size_t at = 0;
    while (at < raw.size() && at < 3 && raw[at] == ' ') at++;
    if (at >= raw.size() || raw[at] != '>') return false;
    at++;
    if (at < raw.size() && raw[at] == ' ') at++;
    inner = raw.substr(at);
    return true;
}

// the Latin-1 letters' upper case, in UTF-8 (U+00E0 to U+00FE but the division sign are the lower case of U+00C0 to U+00DE)
void UpperOne(const std::string& s, size_t& i, std::string& out) {
    const unsigned char c = static_cast<unsigned char>(s[i]);
    if (c >= 'a' && c <= 'z') {
        out += char(c - 32);
    } else if (c == 0xC3 && i + 1 < s.size()) {
        const unsigned char d = static_cast<unsigned char>(s[i + 1]);
        out += char(c);
        out += (d >= 0xA0 && d <= 0xBE && d != 0xB7) ? char(d - 0x20) : char(d);
        i++;
    } else {
        out += char(c);
    }
}

}  // namespace

std::string Upper(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size(); i++) UpperOne(s, i, out);
    return out;
}

std::string Slug(const std::string& title) {
    std::string out;
    bool dash = false;
    for (char ch : title) {
        const unsigned char c = static_cast<unsigned char>(ch);
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c >= 0x80) {
            out += char(c);
            dash = false;
        } else if (c >= 'A' && c <= 'Z') {
            out += char(c + 32);
            dash = false;
        } else if (!dash && !out.empty()) {
            out += '-';
            dash = true;
        }
    }
    while (!out.empty() && out.back() == '-') out.pop_back();
    return out.empty() ? "_" : out;
}

Doc Parse(const std::string& raw) {
    Doc doc;
    const std::vector<std::string> lines = Lines(raw);
    size_t i = 0;
    // front matter: --- on the first line, and another --- later (without it the first line is just text)
    if (!lines.empty() && Trim(lines[0]) == "---") {
        size_t end = 1;
        while (end < lines.size() && Trim(lines[end]) != "---") end++;
        if (end < lines.size()) {
            for (size_t k = 1; k < end; k++) {
                const size_t colon = lines[k].find(':');
                if (colon == std::string::npos) continue;
                const std::string key = Lower(Trim(lines[k].substr(0, colon)));
                std::string value = Trim(lines[k].substr(colon + 1));
                if (value.size() >= 2 && ((value.front() == '"' && value.back() == '"') || (value.front() == '\'' && value.back() == '\'')))
                    value = Trim(value.substr(1, value.size() - 2));
                if (key == "title") doc.title = value;
                else if (key == "author") doc.author = value;
                else if (key == "version") doc.version = value;
                else if (key == "source") doc.source = value;
                else if (key == "updated") doc.updated = value;
            }
            i = end + 1;
        }
    }

    // the body: each heading closes the text before it, which becomes that heading's part
    Flow flow;
    std::vector<std::string> box;
    bool in_box = false;
    int owner = -1;  // the heading whose text is being read
    struct Raw {
        int heading;
        std::vector<Block> blocks;
    };
    std::vector<Raw> sections;
    auto end_box = [&] {
        if (in_box) flow.Push(MakeBox(box));
        box.clear();
        in_box = false;
    };
    auto end_section = [&] {
        end_box();
        sections.push_back({owner, flow.Take()});
    };
    for (; i < lines.size(); i++) {
        const std::string& raw_line = lines[i];
        std::string inner;
        if (BoxLine(raw_line, inner)) {
            if (!in_box) flow.Blank();
            in_box = true;
            box.push_back(inner);
            continue;
        }
        end_box();
        const std::string line = Trim(raw_line);
        if (line.empty()) {
            flow.Blank();
            continue;
        }
        int level = 0;
        std::string title;
        if (HeadingLine(raw_line, level, title)) {
            end_section();
            Heading h;
            h.level = level;
            h.title = title;
            owner = int(doc.headings.size());
            doc.headings.push_back(std::move(h));
            continue;
        }
        flow.Line(line);
    }
    end_section();

    // the facts box leaves its ## heading's text; what is left makes the part, if anything is
    for (Raw& s : sections) {
        if (s.heading < 0) continue;
        Heading& h = doc.headings[size_t(s.heading)];
        if (h.level != 2) continue;
        auto box_at = std::find_if(s.blocks.begin(), s.blocks.end(), [](const Block& b) { return b.kind == Block::Kind::Box; });
        if (box_at == s.blocks.end()) continue;
        h.has_facts = true;
        h.facts = std::move(*box_at);
        s.blocks.erase(box_at);
    }

    // parts, with the paths and the ## each falls under
    std::vector<std::pair<int, std::string>> stack;  // the headings above: level and slug
    std::vector<std::string> heading_path(doc.headings.size());
    {
        for (size_t h = 0; h < doc.headings.size(); h++) {
            while (!stack.empty() && stack.back().first >= doc.headings[h].level) stack.pop_back();
            stack.push_back({doc.headings[h].level, Slug(doc.headings[h].title)});
            std::string path;
            for (const auto& [lv, slug] : stack) path += (path.empty() ? "" : "/") + slug;
            heading_path[h] = path;
        }
    }
    std::map<std::string, int> seen;
    int section = -1;
    for (Raw& s : sections) {
        if (s.heading >= 0) {
            const Heading& h = doc.headings[size_t(s.heading)];
            if (h.level == 1) section = -1;
            else if (h.level == 2) section = s.heading;
        }
        if (s.blocks.empty()) continue;
        Part p;
        p.heading = s.heading;
        p.blocks = std::move(s.blocks);
        if (s.heading < 0) {
            p.title = doc.title.empty() ? "Introduction" : doc.title;
            p.level = 0;
            p.section = -1;
            p.path = "_intro";
        } else {
            const Heading& h = doc.headings[size_t(s.heading)];
            p.title = h.title;
            p.level = h.level;
            p.section = h.level == 1 ? -1 : section;
            p.path = heading_path[size_t(s.heading)];
        }
        p.occurrence = ++seen[p.path];
        if (p.heading >= 0) doc.headings[size_t(p.heading)].part = int(doc.parts.size());
        doc.parts.push_back(std::move(p));
    }

    // where picking a heading goes: its own part, else the first part after it, else the last
    for (size_t h = 0; h < doc.headings.size(); h++) {
        Heading& hd = doc.headings[h];
        if (hd.part >= 0) {
            hd.first_part = hd.part;
            continue;
        }
        int next = int(doc.parts.size()) - 1;
        for (size_t p = 0; p < doc.parts.size(); p++)
            if (doc.parts[p].heading > int(h)) {
                next = int(p);
                break;
            }
        hd.first_part = next;
    }
    if (!doc.parts.empty() && doc.parts[0].heading < 0) doc.toc.push_back({-1, 0, doc.parts[0].title, 0});
    for (size_t h = 0; h < doc.headings.size(); h++) doc.toc.push_back({int(h), doc.headings[h].level, doc.headings[h].title, doc.headings[h].first_part});
    return doc;
}

std::string Doc::Credit() const {
    std::string out;
    auto add = [&](const std::string& s) {
        if (!s.empty()) out += (out.empty() ? "" : " \xC2\xB7 ") + s;
    };
    add(title);
    add(author.empty() ? std::string() : "by " + author);
    add(version);
    add(updated);
    add(source);
    return out;
}

std::pair<int, int> Doc::Section(int p) const {
    if (p < 0 || p >= int(parts.size())) return {0, -1};
    const int s = parts[size_t(p)].section;
    int a = p, b = p;
    while (a > 0 && parts[size_t(a - 1)].section == s) a--;
    while (b + 1 < int(parts.size()) && parts[size_t(b + 1)].section == s) b++;
    return {a, b};
}

std::string Doc::Crumb(int p) const {
    if (p < 0 || p >= int(parts.size())) return {};
    const Part& part = parts[size_t(p)];
    if (part.section < 0) return Upper(part.title);
    const std::string level = Upper(headings[size_t(part.section)].title);
    return part.heading == part.section ? level : level + "  \xE2\x80\xBA  " + Upper(part.title);
}

std::string Doc::PartName(int p) const {
    if (p < 0 || p >= int(parts.size())) return {};
    const Part& part = parts[size_t(p)];
    if (part.level == 3 && part.section >= 0) return headings[size_t(part.section)].title + " \xE2\x80\x93 " + part.title;
    return part.title;
}

std::string Doc::SectionTitle(int p) const {
    if (p < 0 || p >= int(parts.size())) return {};
    const Part& part = parts[size_t(p)];
    return part.section < 0 ? part.title : headings[size_t(part.section)].title;
}

const Block* Doc::Facts(int p) const {
    if (p < 0 || p >= int(parts.size())) return nullptr;
    const int s = parts[size_t(p)].section;
    return s >= 0 && headings[size_t(s)].has_facts ? &headings[size_t(s)].facts : nullptr;
}

// ---- files ----

std::string ReadText(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return {};
    std::ostringstream ss;
    ss << in.rdbuf();
    std::string text = ss.str();
    return text.size() > kMaxFile ? std::string() : text;
}

bool WriteText(const std::filesystem::path& file, const std::string& text) {
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    const std::filesystem::path tmp = file.string() + ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        out << text;
        if (!out) return false;
    }
    std::filesystem::rename(tmp, file, ec);
    if (ec) {
        std::filesystem::remove(tmp, ec);
        return false;
    }
    return true;
}

std::shared_ptr<const Doc> Load(const std::filesystem::path& file) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(file, ec)) return nullptr;
    auto doc = std::make_shared<Doc>(Parse(ReadText(file)));
    return doc->parts.empty() ? nullptr : std::shared_ptr<const Doc>(std::move(doc));
}

std::vector<std::filesystem::path> Candidates(const std::filesystem::path& data_dir, const std::filesystem::path& exe_dir) {
    std::vector<std::filesystem::path> c = {data_dir / "guide" / "guide.md", exe_dir / "guide" / "guide.md"};
#ifdef __APPLE__
    // an app's bundled copy (Contents/MacOS is the executable's folder); elsewhere a folder called Resources beside the program's is not ours to read
    c.push_back(exe_dir.parent_path() / "Resources" / "guide" / "guide.md");
#endif
    return c;
}

std::shared_ptr<const Doc> LoadFirst(const std::vector<std::filesystem::path>& files) {
    for (const std::filesystem::path& f : files)
        if (auto doc = Load(f)) return doc;
    return nullptr;
}

std::filesystem::path PlaceFile(const std::filesystem::path& data_dir) { return data_dir / "guide" / "place.txt"; }

namespace {
std::mutex g_lock;
std::shared_ptr<const Doc> g_current;
}  // namespace

void SetCurrent(std::shared_ptr<const Doc> doc) {
    std::lock_guard lock(g_lock);
    g_current = std::move(doc);
}

std::shared_ptr<const Doc> Current() {
    std::lock_guard lock(g_lock);
    return g_current;
}

void Locate(const std::filesystem::path& data_dir, const std::filesystem::path& exe_dir) { SetCurrent(LoadFirst(Candidates(data_dir, exe_dir))); }

// ---- your place ----

Place PlaceOf(const Doc& doc, int part, int block) {
    Place p;
    if (part < 0 || part >= int(doc.parts.size())) return p;
    p.path = doc.parts[size_t(part)].path;
    p.occurrence = doc.parts[size_t(part)].occurrence;
    p.block = std::max(0, block);
    return p;
}

int PartOf(const Doc& doc, const Place& place) {
    if (place.path.empty()) return -1;
    for (size_t i = 0; i < doc.parts.size(); i++)
        if (doc.parts[i].path == place.path && doc.parts[i].occurrence == std::max(1, place.occurrence)) return int(i);
    return -1;
}

std::string FormatPlace(const Place& place) {
    return "part=" + place.path + "\noccurrence=" + std::to_string(place.occurrence) + "\nblock=" + std::to_string(place.block) + "\n";
}

bool ParsePlace(const std::string& text, Place& place) {
    Place p;
    bool has_path = false;
    for (const std::string& raw : Lines(text)) {
        const size_t eq = raw.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = Trim(raw.substr(0, eq)), value = Trim(raw.substr(eq + 1));
        if (key == "part") {
            p.path = value;
            has_path = !value.empty();
        } else if (key == "occurrence" || key == "block") {
            char* end = nullptr;
            const long n = std::strtol(value.c_str(), &end, 10);
            if (value.empty() || *end || n < 0 || n > 1000000) continue;
            (key == "block" ? p.block : p.occurrence) = int(n);
        }
    }
    if (!has_path) return false;
    if (p.occurrence < 1) p.occurrence = 1;
    place = p;
    return true;
}

}  // namespace guide
