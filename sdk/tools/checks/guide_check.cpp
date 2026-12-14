// A game's guide (runtime/core/guide.h), read with no window and no game: the made up guide of tools/checks/fixture/guide.md (an invented game,
// "Mireglass": no word of any real guide) and strings made here for the cases a file in the repository would not keep (CRLF, a byte order mark, an
// empty file). It checks the front matter, the headings, paragraphs joined from wrapped lines, list items, boxes with a title and a list, bold,
// the markup the format does not have (shown as plain text), the parts and which headings are not one, the facts box rule, the sections the
// reader pages through, the header and credit lines, your place (by heading path, with repeated names), where the game looks for the guide and
// that the first of the files with a guide wins, and that no input, however broken, ends in a crash or a part that points nowhere.
// tools/checks/check_guide.sh builds and runs it: guide_check <fixture guide.md> <a folder to write in>.
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

#include "core/guide.h"

namespace {

int g_fail = 0, g_pass = 0;
void Check(bool ok, const std::string& what) {
    std::printf("%s  %s\n", ok ? "PASS" : "FAIL", what.c_str());
    (ok ? g_pass : g_fail)++;
}

std::string Plain(const guide::Spans& s) {
    std::string t;
    for (const guide::Span& x : s) t += x.text;
    return t;
}

// a block as one line of text, to compare two readings of the same guide
std::string Dump(const guide::Block& b) {
    switch (b.kind) {
        case guide::Block::Kind::Paragraph: return "P:" + Plain(b.spans);
        case guide::Block::Kind::Bullet: return "-:" + Plain(b.spans);
        case guide::Block::Kind::Box: {
            std::string t = "[" + b.title + "|";
            for (const guide::Block& i : b.items) t += Dump(i) + ";";
            return t + "]";
        }
    }
    return {};
}
std::string Dump(const guide::Doc& d) {
    std::string t = d.title + "/" + d.author + "/" + d.version + "/" + d.updated + "/" + d.source + "\n";
    for (const guide::Heading& h : d.headings) t += "H" + std::to_string(h.level) + ":" + h.title + ">" + std::to_string(h.part) + "," + std::to_string(h.first_part) + (h.has_facts ? "F" + Dump(h.facts) : "") + "\n";
    for (const guide::Part& p : d.parts) {
        t += "part " + p.title + " @" + p.path + "#" + std::to_string(p.occurrence) + " s" + std::to_string(p.section) + "\n";
        for (const guide::Block& b : p.blocks) t += "  " + Dump(b) + "\n";
    }
    return t;
}

std::string CrLf(const std::string& s) {
    std::string out;
    for (char c : s) {
        if (c == '\n') out += '\r';
        out += c;
    }
    return out;
}

int PartTitled(const guide::Doc& d, const std::string& title, int nth = 1) {
    for (size_t i = 0; i < d.parts.size(); i++)
        if (d.parts[i].title == title && --nth == 0) return int(i);
    return -1;
}

// a part's blocks are all there is of its text: no part is empty, and every pointer between the parts and the headings stays inside
bool Sane(const guide::Doc& d) {
    for (size_t i = 0; i < d.parts.size(); i++) {
        const guide::Part& p = d.parts[i];
        if (p.blocks.empty() || p.occurrence < 1 || p.path.empty() || p.heading >= int(d.headings.size()) || p.section >= int(d.headings.size())) return false;
        if (p.heading >= 0 && d.headings[size_t(p.heading)].part != int(i)) return false;
    }
    for (const guide::Heading& h : d.headings)
        if (!d.parts.empty() && (h.first_part < 0 || h.first_part >= int(d.parts.size()))) return false;
    for (const guide::Entry& e : d.toc)
        if (!d.parts.empty() && (e.part < 0 || e.part >= int(d.parts.size()))) return false;
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "usage: guide_check <guide.md> <folder>\n");
        return 2;
    }
    namespace fs = std::filesystem;
    const fs::path fixture = argv[1], work = argv[2];
    fs::remove_all(work);
    fs::create_directories(work);
    const std::string text = guide::ReadText(fixture);
    Check(!text.empty(), "the made up guide is there to read");
    const guide::Doc d = guide::Parse(text);

    // ---- the front matter ----
    Check(d.title == "Mireglass: The Invented Walkthrough" && d.author == "Ottilie Marsh" && d.version == "1.2" && d.updated == "2031" && d.source == "The Mireglass Notebook",
          "front matter: title (with a colon in it), author, version, updated and source; a key nobody reads (colour) is let go");
    Check(d.Credit() == "Mireglass: The Invented Walkthrough \xC2\xB7 by Ottilie Marsh \xC2\xB7 1.2 \xC2\xB7 2031 \xC2\xB7 The Mireglass Notebook", "the credit line: title, by author, version, updated, source");
    {
        const guide::Doc some = guide::Parse("---\nauthor: Someone\nsource: Somewhere\n---\ntext\n");
        Check(some.Credit() == "by Someone \xC2\xB7 Somewhere" && guide::Parse("text").Credit().empty(), "the credit line has only the fields there are, and is empty with none");
        const guide::Doc quoted = guide::Parse("---\ntitle: \"Quoted Title\"\nTITLE2: x\n  Author :  Spaced  \n---\ntext\n");
        Check(quoted.title == "Quoted Title" && quoted.author == "Spaced", "front matter: quotes around a value come off, keys are trimmed and not case sensitive, values are trimmed");
        const guide::Doc open = guide::Parse("---\ntitle: Never Closed\ntext after\n");
        Check(open.title.empty() && open.parts.size() == 1 && open.parts[0].blocks.size() == 1, "a --- on the first line with no second one is not front matter: it is text");
        const guide::Doc late = guide::Parse("text first\n---\ntitle: Not Front Matter\n---\n");
        Check(late.title.empty(), "--- that is not on the first line is not front matter");
    }

    // ---- headings and parts ----
    Check(d.headings.size() == 11, "the headings: 11 (#, ##, ### are headings; #### is text); got " + std::to_string(d.headings.size()));
    Check(d.parts.size() == 9, "the parts: 9; got " + std::to_string(d.parts.size()));
    Check(Sane(d), "every part has text, a path, and points at a real heading; every heading and contents line points at a real part");
    Check(!d.parts.empty() && d.parts[0].title == "Mireglass: The Invented Walkthrough" && d.parts[0].heading == -1 && d.parts[0].level == 0 && d.parts[0].path == "_intro",
          "the text before the first heading is the first part, titled by the front matter's title");
    Check(guide::Parse("Only some text.").parts.size() == 1 && guide::Parse("Only some text.").parts[0].title == "Introduction", "with no title the first text is titled Introduction");
    {
        std::string titles;
        for (const guide::Part& p : d.parts) titles += p.title + "|";
        Check(titles == "Mireglass: The Invented Walkthrough|Walkthrough|The Salt Cellar|Wren|Tobias|Wren|Pews|Bell|Notes|", "the parts in order: " + titles);
    }
    const int cellar = PartTitled(d, "The Salt Cellar"), wren1 = PartTitled(d, "Wren", 1), wren2 = PartTitled(d, "Wren", 2), tobias = PartTitled(d, "Tobias"), pews = PartTitled(d, "Pews"),
              bell = PartTitled(d, "Bell"), notes = PartTitled(d, "Notes");
    // a heading with no text (or only the facts box) is not a part, and picking it goes to the first part after it
    {
        int chapel = -1, empty_level = -1, appendix = -1;
        for (size_t i = 0; i < d.headings.size(); i++) {
            if (d.headings[i].title == "The Drowned Chapel") chapel = int(i);
            if (d.headings[i].title == "Empty Level") empty_level = int(i);
            if (d.headings[i].title == "Appendix") appendix = int(i);
        }
        Check(chapel >= 0 && d.headings[size_t(chapel)].part == -1 && d.headings[size_t(chapel)].first_part == pews, "a ## with no text of its own is not a part; picking it goes to its first part");
        Check(empty_level >= 0 && d.headings[size_t(empty_level)].part == -1 && d.headings[size_t(empty_level)].has_facts && d.headings[size_t(empty_level)].first_part == notes,
              "a ## with only the facts box is not a part either; picking it goes to the first part after it");
        Check(appendix >= 0 && d.headings[size_t(appendix)].part == -1 && d.headings[size_t(appendix)].first_part == notes, "a # with no text is not a part: it goes to the part after it");
        Check(d.toc.size() == 12 && d.toc[0].heading == -1 && d.toc[0].level == 0 && d.toc[1].title == "Walkthrough" && d.toc[1].level == 1 && d.toc[1].part == 1, "the contents: the first text, then every heading, with where each goes");
    }

    // ---- what is in a part ----
    {
        const guide::Part& p = d.parts[size_t(wren1)];
        // blocks: a paragraph, two list items, a box, a paragraph
        Check(p.blocks.size() == 5 && p.blocks[0].kind == guide::Block::Kind::Paragraph && p.blocks[1].kind == guide::Block::Kind::Bullet && p.blocks[2].kind == guide::Block::Kind::Bullet &&
                  p.blocks[3].kind == guide::Block::Kind::Box && p.blocks[4].kind == guide::Block::Kind::Paragraph,
              "a part's blocks, in order: paragraph, two list items, a box, a paragraph");
        Check(Plain(p.blocks[0].spans) == "Wren starts by the door. Take the brass key from the shelf, then go down the stairs. The next line is wrapped over three lines in the file and is still one paragraph.",
              "lines of a paragraph are joined with a space");
        Check(p.blocks[0].spans.size() == 3 && p.blocks[0].spans[1].bold && p.blocks[0].spans[1].text == "brass key" && !p.blocks[0].spans[0].bold && !p.blocks[0].spans[2].bold, "**bold** is a bold span, the words around it are not");
        Check(Plain(p.blocks[1].spans) == "First step: light the lantern." && p.blocks[1].spans[1].bold, "a list item, with bold in it");
        Check(Plain(p.blocks[2].spans) == "Second step: carry it down, and mind the wet stair at the bottom, which is the same item.", "a line after a list item with no blank line joins that item");
        const guide::Block& box = p.blocks[3];
        Check(box.title == "Careful here" && box.items.size() == 3 && box.items[0].kind == guide::Block::Kind::Paragraph && Plain(box.items[0].spans) == "The water rises when the bell rings." &&
                  box.items[1].kind == guide::Block::Kind::Bullet && Plain(box.items[1].spans) == "Wait for the bell to stop" && box.items[2].kind == guide::Block::Kind::Bullet,
              "a > box: its **Title** first line is its title, then a paragraph and list items (a > alone is a blank line)");
        Check(Plain(p.blocks[4].spans) == "Last, wait at the bottom.", "text after a box is a paragraph again");
    }
    // markup the format does not have is plain text, never an error
    {
        const guide::Part& intro = d.parts[0];
        Check(intro.blocks.size() == 2, "the first text has two paragraphs");
        const std::string second = Plain(intro.blocks[1].spans);
        Check(second.find("*star pair*") != std::string::npos && second.find("a lone ** pair") != std::string::npos && second.find("<b>tag</b>") != std::string::npos &&
                  second.find("[link](nowhere)") != std::string::npos,
              "*italic*, a lone **, HTML and a link are shown as they are");
        Check(intro.blocks[1].spans.size() == 3 && intro.blocks[1].spans[1].bold && intro.blocks[1].spans[1].text == "bold words", "the one real **bold** in that text is still bold");
        const guide::Part& c = d.parts[size_t(cellar)];
        Check(c.blocks.size() == 1 && Plain(c.blocks[0].spans) == "#### Four hashes are only text", "#### is a paragraph of plain text, not a heading");
        const guide::Part& n = d.parts[size_t(notes)];
        Check(n.blocks.size() == 2 && Plain(n.blocks[0].spans).find("| a | table |") == 0, "a table is plain text");
        Check(Plain(d.parts[size_t(pews)].blocks[0].spans).find("1. This is not a list and 2. neither is this.") != std::string::npos, "a numbered list is plain text");
        const guide::Doc odd = guide::Parse("#NoSpace\n\n# \n\n#### x\n\n# **Bold** Title ##\n\nbody\n\n```\ncode\n```\n");
        Check(odd.headings.size() == 1 && odd.headings[0].title == "Bold Title" && odd.parts.size() == 2 && odd.parts[0].title == "Introduction" && odd.parts[0].blocks.size() == 3,
              "#NoSpace, an empty heading and #### are text (or nothing); a heading's closing # and ** come off; a code fence is text");
    }
    // the facts box
    {
        const guide::Heading* h = nullptr;
        for (const guide::Heading& x : d.headings)
            if (x.title == "The Salt Cellar") h = &x;
        Check(h && h->has_facts && h->facts.title == "At a glance" && h->facts.items.size() == 3 && Plain(h->facts.items[0].spans) == "Play as: Wren, Tobias", "the facts box: the first box in a ## heading's own text");
        Check(d.parts[size_t(cellar)].blocks.size() == 1, "the facts box is kept apart: it is not one of the part's blocks");
        Check(d.Facts(wren1) == &h->facts && d.Facts(cellar) == &h->facts && d.Facts(notes) == nullptr && d.Facts(0) == nullptr, "a part has the facts box of the ## it falls under, and none under no ##");
        const guide::Doc f = guide::Parse("## A\n\n> **First**\n> one\n\n> **Second**\n> two\n\n### B\n\n> **Not facts**\n> three\n\n## C\n\n# D\n\n> **Under a one**\n> four\n");
        const guide::Heading &a = f.headings[0], &c = f.headings[2], &dd = f.headings[3];
        Check(a.has_facts && a.facts.title == "First" && f.parts[0].blocks.size() == 1 && f.parts[0].blocks[0].title == "Second",
              "only the first box of the ## is the facts box: a second box stays in the part");
        Check(!f.headings[1].has_facts && f.parts[1].blocks.size() == 1 && f.parts[1].blocks[0].kind == guide::Block::Kind::Box, "a box under a ### is the part's own, not facts");
        Check(!c.has_facts && !dd.has_facts && f.parts.size() == 3 && f.parts[2].title == "D", "a box under a # is not facts either; it is its part");
        const guide::Doc g = guide::Parse("## Only Facts\n> **F**\n> x\n\n## Next\n\ntext\n");
        Check(g.parts.size() == 1 && g.parts[0].title == "Next" && g.headings[0].first_part == 0, "a ## whose text is only the facts box is no part");
    }

    // ---- sections, header and name for the reader ----
    {
        Check(d.parts[size_t(wren1)].section >= 0 && d.parts[size_t(wren1)].section == d.parts[size_t(cellar)].section && d.parts[size_t(pews)].section != d.parts[size_t(wren1)].section &&
                  d.parts[0].section == -1 && d.parts[1].section == -1,
              "the ## a part falls under: its own, or the one above a ###; none for the first text and a # with text");
        Check(d.Section(wren1) == std::make_pair(cellar, wren2) && d.Section(cellar) == std::make_pair(cellar, wren2) && d.Section(tobias) == std::make_pair(cellar, wren2),
              "a section is the run of parts under one ##: the ##'s own text and its ### parts");
        Check(d.Section(pews) == std::make_pair(pews, bell) && d.Section(notes) == std::make_pair(notes, notes) && d.Section(0) == std::make_pair(0, 1) && d.Section(99).second < d.Section(99).first,
              "sections: two ### parts, a ## with one part, the first text with the # after it (they fall under no ##); no section for a part that is not there");
        Check(d.Crumb(wren1) == "THE SALT CELLAR  \xE2\x80\xBA  WREN" && d.Crumb(cellar) == "THE SALT CELLAR" && d.Crumb(1) == "WALKTHROUGH" && d.Crumb(0) == "MIREGLASS: THE INVENTED WALKTHROUGH",
              "the header: LEVEL › PART in capitals; the ## alone for its own text; the title alone when there is no ##");
        Check(d.SectionTitle(wren1) == "The Salt Cellar" && d.SectionTitle(1) == "Walkthrough" && d.SectionTitle(0) == d.title, "the right panel's title: the ##, else the part's own");
        Check(guide::Upper("caf\xC3\xA9 \xC3\xB7 \xC3\xBE x\xE2\x80\xBA") == "CAF\xC3\x89 \xC3\xB7 \xC3\x9E X\xE2\x80\xBA", "capitals: ASCII and the Latin-1 letters; the division sign and other characters stay");
    }

    // ---- the same text in other forms ----
    {
        const std::string want = Dump(d);
        Check(Dump(guide::Parse(CrLf(text))) == want, "CRLF line ends read the same as LF");
        std::string cr = text;
        for (char& c : cr)
            if (c == '\n') c = '\r';
        Check(Dump(guide::Parse(cr)) == want, "a lone CR line end reads the same too");
        Check(Dump(guide::Parse("\xEF\xBB\xBF" + text)) == want, "a UTF-8 byte order mark at the start is let go (the front matter is still found)");
        const guide::Doc empty = guide::Parse("");
        Check(empty.parts.empty() && empty.headings.empty() && empty.toc.empty() && empty.Credit().empty(), "an empty file has no parts, no headings, no contents");
        Check(guide::Parse("\n\n   \n\t\n").parts.empty() && guide::Parse("---\ntitle: T\n---\n").parts.empty() && guide::Parse("# Heading only\n").parts.empty(), "a file of blanks, of front matter alone, of a heading alone: no parts");
        // a closing run of # is dropped only after a space (CommonMark): "C#" is a name
        const guide::Doc hashes = guide::Parse("# C#\n\nOne.\n\n## Title ##\n\nTwo.\n\n### Learning C# ###\n\nThree.\n\n## Sharp#\n\nFour.\n\n## A #b #\n\nFive.\n");
        Check(hashes.headings.size() == 5 && hashes.headings[0].title == "C#" && hashes.headings[1].title == "Title" && hashes.headings[2].title == "Learning C#" && hashes.headings[3].title == "Sharp#" &&
                  hashes.headings[4].title == "A #b",
              "a heading's closing run of # is cut only after a space: '# C#' keeps its #, '## Title ##' loses its run, 'Learning C# ###' keeps the C#, '## A #b #' keeps #b");
        Check(guide::Parse("# #\n\nNo heading here.\n").headings.empty(), "a line of # and nothing else is not a heading");
        const guide::Doc plain = guide::Parse("No headings at all.\n\nJust two paragraphs.");
        Check(plain.headings.empty() && plain.parts.size() == 1 && plain.parts[0].blocks.size() == 2 && plain.toc.size() == 1 && plain.Crumb(0) == "INTRODUCTION", "text with no headings is one part");
        const guide::Doc utf = guide::Parse("# Caf\xC3\xA9 \xE6\xBC\xA2\n\nText with \xE6\xBC\xA2 and \xF0\x9F\x98\x80 and a broken byte \xC3 here.\n");
        Check(utf.parts.size() == 1 && utf.parts[0].title == "Caf\xC3\xA9 \xE6\xBC\xA2" && utf.parts[0].path == "caf\xC3\xA9-\xE6\xBC\xA2", "UTF-8 is kept as it is, in titles, paths and text; a broken byte is no problem");
    }

    // ---- your place ----
    {
        bool round = true;
        for (size_t i = 0; i < d.parts.size(); i++) {
            const guide::Place p = guide::PlaceOf(d, int(i), 3);
            guide::Place back;
            round = round && guide::ParsePlace(guide::FormatPlace(p), back) && back.path == p.path && back.occurrence == p.occurrence && back.block == 3 && guide::PartOf(d, back) == int(i);
        }
        Check(round, "a place written and read back names the same part and block, for every part");
        const guide::Place a = guide::PlaceOf(d, wren1, 2), b = guide::PlaceOf(d, wren2, 0);
        Check(a.path == "walkthrough/the-salt-cellar/wren" && a.path == b.path && a.occurrence == 1 && b.occurrence == 2, "the two Wren parts have one path and the occurrence tells them apart");
        Check(guide::FormatPlace(a) == "part=walkthrough/the-salt-cellar/wren\noccurrence=1\nblock=2\n", "the place file is three lines: part, occurrence, block");
        Check(guide::PartOf(d, b) == wren2 && guide::PartOf(d, a) == wren1, "repeated names: the occurrence picks the right one");
        guide::Place gone = b;
        gone.occurrence = 3;
        guide::Place other;
        other.path = "walkthrough/nowhere";
        Check(guide::PartOf(d, gone) == -1 && guide::PartOf(d, other) == -1 && guide::PartOf(d, guide::Place{}) == -1, "a place the guide has no part for (a path that went, an occurrence past the last) is no part");
        guide::Place q;
        Check(!guide::ParsePlace("", q) && !guide::ParsePlace("block=3\n", q) && !guide::ParsePlace("part=\nblock=1\n", q) && !guide::ParsePlace("garbage\n\x01\x02", q), "an empty, unreadable or part-less place file is no place");
        Check(guide::ParsePlace("part=a/b\r\nblock=-4\nocc=1\noccurrence=zero\nextra=1\n", q) && q.path == "a/b" && q.occurrence == 1 && q.block == 0, "a place file with bad numbers or other keys: the good keys are read, the rest left at 1 and 0");
        Check(guide::PlaceOf(d, 99, 1).path.empty() && guide::PlaceOf(d, 0, -5).block == 0, "a place of a part that is not there has no path; a block below 0 is 0");
    }

    // ---- where the game looks, and the files ----
    {
        const fs::path data = work / "data", exe = work / "app" / "MacOS", res = work / "app" / "Resources";
        const std::vector<fs::path> c = guide::Candidates(data, exe);
#ifdef __APPLE__
        Check(c.size() == 3 && c[0] == data / "guide" / "guide.md" && c[1] == exe / "guide" / "guide.md" && c[2] == res / "guide" / "guide.md",
              "the places to look: the data folder's guide folder (the player's own), the folder beside the executable, the app's Resources");
        const fs::path bundled = res;
#else
        Check(c.size() == 2 && c[0] == data / "guide" / "guide.md" && c[1] == exe / "guide" / "guide.md",
              "the places to look: the data folder's guide folder (the player's own), the folder beside the executable; no Resources folder off the program's parent");
        const fs::path bundled = exe;
#endif
        Check(guide::LoadFirst(c) == nullptr && guide::Load(data / "guide" / "guide.md") == nullptr, "no guide anywhere: none");
        Check(guide::WriteText(bundled / "guide" / "guide.md", "# Bundled\n\nThe game's own.\n") && guide::LoadFirst(c) && guide::LoadFirst(c)->parts[0].title == "Bundled", "only the bundled copy: it is the guide");
        Check(guide::WriteText(data / "guide" / "guide.md", "") && guide::LoadFirst(c) && guide::LoadFirst(c)->parts[0].title == "Bundled", "the player's file is empty: no guide in it, so the bundled one still serves");
        Check(guide::WriteText(data / "guide" / "guide.md", "# Mine\n\nThe player's own.\n") && guide::LoadFirst(c)->parts[0].title == "Mine", "a guide in the data folder wins over the bundled one");
        guide::Locate(data, exe);
        Check(guide::Current() && guide::Current()->parts[0].title == "Mine", "Locate makes the first of them the game's guide");
        fs::remove_all(data);
        fs::remove_all(bundled / "guide");
        fs::remove_all(res);
        guide::Locate(data, exe);
        Check(!guide::Current(), "Locate with no file: the game has no guide");
        const fs::path place = guide::PlaceFile(data);
        Check(place == data / "guide" / "place.txt", "your place is the data folder's guide/place.txt");
        Check(guide::ReadText(place).empty() && guide::WriteText(place, guide::FormatPlace(guide::PlaceOf(d, wren2, 4))) && fs::exists(place) && !fs::exists(place.string() + ".tmp"),
              "writing the place makes the folder, leaves no temporary file, and a place file that is not there reads as empty");
        guide::Place back;
        Check(guide::ParsePlace(guide::ReadText(place), back) && guide::PartOf(d, back) == wren2 && back.block == 4, "the place file read back");
        guide::SetCurrent(nullptr);
    }

    // ---- nothing breaks it ----
    {
        // deterministic noise made of the format's own characters, and a file cut off at every length
        uint32_t seed = 12345;
        auto next = [&] {
            seed = seed * 1664525u + 1013904223u;
            return seed >> 8;
        };
        const char* bits[] = {"#", "##", "###", "####", " ", "\n", "\n\n", ">", "> ", "- ", "**", "*", "---\n", "title: x\n", "**T**", "word", "\r\n", "\xC3", "\xE2\x80", "\t", "|", "`"};
        bool sane = true;
        int parsed = 0;
        for (int n = 0; n < 3000 && sane; n++) {
            std::string s;
            const int len = 1 + int(next() % 40);
            for (int k = 0; k < len; k++) s += bits[next() % (sizeof bits / sizeof *bits)];
            const guide::Doc x = guide::Parse(s);
            sane = Sane(x);
            for (size_t i = 0; i < x.parts.size() && sane; i++) sane = guide::PartOf(x, guide::PlaceOf(x, int(i), 0)) == int(i);
            parsed++;
        }
        Check(sane && parsed == 3000, "3000 files of broken markup: none is a crash, every part has text and points at real headings, and every part is found again by its place");
        bool cut = true;
        for (size_t n = 0; n <= text.size(); n += 7) cut = cut && Sane(guide::Parse(text.substr(0, n)));
        Check(cut, "the made up guide cut off at every seventh byte: always readable");
    }

    std::printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
