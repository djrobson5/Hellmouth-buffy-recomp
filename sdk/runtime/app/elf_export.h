#pragma once
// Reads symbols of an ELF shared object from the file alone, as app/macho_export.h does for a dylib: nothing is loaded or run, so it is safe
// on a library that may be stale, damaged or built for another program (a dlopen would bind its names to the running program's and fail),
// and it works on any machine. Android's game code library exports X86GameCodeStamp, which says what it was built for (cpu/dispatch.cpp,
// app/game_build.cpp); the runtime's own file (libmain.so) is read for the names it defines (dispatch::Load).
// Only 64 bit little endian aarch64 files are read, as lld writes them: the dynamic symbol table (.dynsym, found by the section headers) gives
// a symbol's address and the PT_LOAD segments turn that into a place in the file. Every size and offset is checked against the file's size.
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace elf {

constexpr uint16_t kTypeExec = 2, kTypeDyn = 3;

namespace detail {

inline uint16_t U16(const uint8_t* p) { return uint16_t(p[0] | p[1] << 8); }
inline uint32_t U32(const uint8_t* p) { return uint32_t(p[0] | p[1] << 8 | p[2] << 16 | uint32_t(p[3]) << 24); }
inline uint64_t U64(const uint8_t* p) { return uint64_t(U32(p)) | uint64_t(U32(p + 4)) << 32; }

struct Segment {
    uint64_t vaddr, filesize, offset;
};

struct Image {
    std::ifstream f;
    uint64_t size = 0;
    std::vector<Segment> segments;
    std::vector<uint8_t> symbols, strings;  // .dynsym (24 bytes a symbol) and the string table it names

    std::vector<uint8_t> Read(uint64_t at, uint64_t len) {
        std::vector<uint8_t> b;
        if (at > size || len > size - at) return b;
        b.resize(size_t(len));
        f.clear();
        f.seekg(std::streamoff(at));
        f.read(reinterpret_cast<char*>(b.data()), std::streamsize(len));
        b.resize(size_t(f.gcount() > 0 ? f.gcount() : 0));
        return b;
    }

    // false with why (a sentence that goes after "the linked file") when the file is not an aarch64 ELF shared library (or, with shared_only false, a PIE
    // executable) that has a .dynsym
    bool Open(const std::filesystem::path& path, bool shared_only, std::string& why) {
        f.open(path, std::ios::binary | std::ios::ate);
        if (!f) {
            why = "cannot be opened";
            return false;
        }
        const std::streamoff end = f.tellg();
        if (end < 0) {
            why = "cannot be read";
            return false;
        }
        size = uint64_t(end);
        std::vector<uint8_t> head = Read(0, 64);
        if (head.size() < 64 || std::memcmp(head.data(), "\x7f" "ELF", 4) != 0 || head[4] != 2 || head[5] != 1) {  // ELFCLASS64, ELFDATA2LSB
            why = "is not a 64 bit little endian ELF file";
            return false;
        }
        if (U16(&head[18]) != 183) {  // EM_AARCH64
            why = "is not for arm64";
            return false;
        }
        const uint16_t type = U16(&head[16]);
        if (type != kTypeDyn && (shared_only || type != kTypeExec)) {
            why = shared_only ? "is not a shared library" : "is not a shared library or an executable";
            return false;
        }
        const uint64_t phoff = U64(&head[32]), shoff = U64(&head[40]);
        const uint16_t phentsize = U16(&head[54]), phnum = U16(&head[56]), shentsize = U16(&head[58]), shnum = U16(&head[60]);
        if (phentsize != 56 || shentsize != 64 || !phnum || !shnum || phoff > size || uint64_t(phnum) * 56 > size - phoff || shoff > size ||
            uint64_t(shnum) * 64 > size - shoff) {
            why = "has an impossible header";
            return false;
        }
        std::vector<uint8_t> ph = Read(phoff, uint64_t(phnum) * 56), sh = Read(shoff, uint64_t(shnum) * 64);
        if (ph.size() != uint64_t(phnum) * 56 || sh.size() != uint64_t(shnum) * 64) {
            why = "is cut short";
            return false;
        }
        for (uint16_t i = 0; i < phnum; i++) {
            const uint8_t* p = &ph[size_t(i) * 56];  // p_type, p_flags, p_offset, p_vaddr, p_paddr, p_filesz
            if (U32(p) != 1) continue;               // PT_LOAD
            Segment s{U64(p + 16), U64(p + 32), U64(p + 8)};
            if (s.vaddr + s.filesize >= s.vaddr && s.offset <= size && s.filesize <= size - s.offset) segments.push_back(s);
        }
        for (uint16_t i = 0; i < shnum; i++) {
            const uint8_t* s = &sh[size_t(i) * 64];  // sh_name, sh_type, sh_flags, sh_addr, sh_offset, sh_size, sh_link
            if (U32(s + 4) != 11) continue;          // SHT_DYNSYM
            const uint64_t off = U64(s + 24), len = U64(s + 32);
            const uint32_t link = U32(s + 40);
            if (link >= shnum || off > size || len > size - off) break;
            const uint8_t* str = &sh[size_t(link) * 64];
            const uint64_t stroff = U64(str + 24), strlen_ = U64(str + 32);
            if (stroff > size || strlen_ > size - stroff) break;
            symbols = Read(off, len);
            strings = Read(stroff, strlen_);
            if (symbols.size() != len || strings.size() != strlen_) break;
            return true;
        }
        why = "has no dynamic symbol table";
        return false;
    }

    // the defined symbols (a section index, global or weak), in file order: the name and the address
    template <class Fn>
    void EachDefined(Fn&& fn) const {
        for (size_t at = 24; at + 24 <= symbols.size(); at += 24) {  // the first entry is the null symbol
            const uint8_t* sym = &symbols[at];                       // st_name, st_info, st_other, st_shndx, st_value, st_size
            const uint32_t name = U32(sym);
            const uint8_t bind = sym[4] >> 4;
            if (U16(sym + 6) == 0 || (bind != 1 && bind != 2) || name >= strings.size()) continue;  // undefined, local, or no name
            const char* text = reinterpret_cast<const char*>(&strings[name]);
            size_t n = 0;
            while (n < strings.size() - name && text[n]) n++;
            if (n == strings.size() - name || n == 0) continue;
            fn(std::string(text, n), U64(sym + 8));
        }
    }
};

}  // namespace detail

// The text of the symbol `name` in a shared library (a data symbol: an array of chars, as `extern "C" const char X86GameCodeStamp[]`). False
// with why (a sentence that goes after "the linked file") when the file is not a shared library that has it.
inline bool ReadExportedText(const std::filesystem::path& path, const char* name, std::string& out, std::string& why) {
    detail::Image image;
    if (!image.Open(path, true, why)) return false;
    bool found = false;
    uint64_t value = 0;
    image.EachDefined([&](const std::string& n, uint64_t v) {
        if (!found && n == name) {
            found = true;
            value = v;
        }
    });
    if (!found) {
        why = std::string("does not export ") + name;
        return false;
    }
    for (const detail::Segment& s : image.segments) {
        if (value < s.vaddr || value - s.vaddr >= s.filesize) continue;
        std::vector<uint8_t> text = image.Read(s.offset + (value - s.vaddr), std::min<uint64_t>(512, s.filesize - (value - s.vaddr)));
        size_t len = 0;
        while (len < text.size() && text[len]) len++;
        if (len == text.size()) {
            why = std::string("has an unterminated ") + name;
            return false;
        }
        out.assign(reinterpret_cast<const char*>(text.data()), len);
        return true;
    }
    why = std::string("has ") + name + " outside its file";
    return false;
}

// The names a shared library (or a PIE executable) defines and exports whose name starts with `prefix` ("sub_"), for a program to know what
// its runtime overrides without asking its loader. False with why when the file is not an arm64 ELF with a dynamic symbol table.
inline bool DefinedNames(const std::filesystem::path& path, const char* prefix, std::vector<std::string>& out, std::string& why) {
    detail::Image image;
    if (!image.Open(path, false, why)) return false;
    const size_t n = std::strlen(prefix);
    image.EachDefined([&](const std::string& name, uint64_t) {
        if (name.compare(0, n, prefix) == 0) out.push_back(name);
    });
    return true;
}

}  // namespace elf
