#include "xbe/dashboard_icon.h"

#include <cstdio>
#include <cstring>
#include <system_error>

#include "gpu/texture_pack.h"
#include "xbe/xbe.h"

namespace xbe {

namespace {

constexpr uint32_t kHeaderMin = 0x20;  // the format dword at +0x18 is in the header

uint32_t U32(const uint8_t* p) {
    uint32_t v;
    std::memcpy(&v, p, 4);
    return v;
}

std::string Hex(uint32_t v) {
    char s[16];
    std::snprintf(s, sizeof s, "0x%X", v);
    return s;
}

}  // namespace

bool DecodeXpr0(const uint8_t* data, size_t size, IconPicture& out, std::string& why) {
    if (!data || size < kHeaderMin || std::memcmp(data, "XPR0", 4)) {
        why = "not an XPR0 resource";
        return false;
    }
    const uint32_t header = U32(data + 8), format_dword = U32(data + 0x18);
    if (header < kHeaderMin || header > size) {
        why = "the XPR0 header size " + Hex(header) + " is outside the section (" + Hex(uint32_t(size)) + " bytes)";
        return false;
    }
    if (format_dword & 4 || (format_dword >> 4 & 0xF) != 2) {
        why = "the XPR0 texture is not a plain 2D one (format dword " + Hex(format_dword) + ")";
        return false;
    }
    const uint32_t d3d_format = format_dword >> 8 & 0xFF;
    gpu::pack::Format format;
    switch (d3d_format) {
        case 0x0C: format = gpu::pack::Format::BC1; break;  // DXT1
        case 0x0E: format = gpu::pack::Format::BC2; break;  // DXT3
        case 0x0F: format = gpu::pack::Format::BC3; break;  // DXT5
        default: why = "the XPR0 texture's format " + Hex(d3d_format) + " is not DXT1, DXT3 or DXT5"; return false;
    }
    const uint32_t width = 1u << (format_dword >> 20 & 0xF), height = 1u << (format_dword >> 24 & 0xF);
    const uint64_t blocks = uint64_t((width + 3) / 4) * ((height + 3) / 4);
    const uint64_t need = blocks * (format == gpu::pack::Format::BC1 ? 8 : 16);
    if (need > size - header) {
        why = "the XPR0 pixels (" + std::to_string(width) + "x" + std::to_string(height) + ", " + std::to_string(need) +
              " bytes) do not fit in the section";
        return false;
    }
    const std::vector<uint8_t> level(data + header, data + header + need);
    IconPicture picture;
    if (!gpu::pack::ToRgba(format, width, height, level, picture.rgba)) {
        why = "the XPR0 pixels could not be decoded";
        return false;
    }
    picture.width = width;
    picture.height = height;
    out = std::move(picture);
    return true;
}

bool DashboardIcon(const std::vector<uint8_t>& bytes, IconPicture& out, std::string& why) {
    Image image;
    if (!image.Parse(bytes, why)) {
        why = "the XBE could not be read: " + why;
        return false;
    }
    for (const Section& s : image.sections) {
        if (s.name != "$$XTIMAGE") continue;
        if (!image.Fits(s.raw, s.rsize)) {
            why = "the XBE's $$XTIMAGE section is outside the file";
            return false;
        }
        return DecodeXpr0(image.file.data() + s.raw, s.rsize, out, why);
    }
    why = "the XBE has no $$XTIMAGE section";
    return false;
}

bool WriteDashboardIcon(const std::vector<uint8_t>& bytes, const std::filesystem::path& png, std::string& why) {
    IconPicture picture;
    if (!DashboardIcon(bytes, picture, why)) return false;
    if (!gpu::pack::WritePng(png, picture.width, picture.height, picture.rgba)) {
        why = "could not write " + png.string();
        return false;
    }
    return true;
}

}  // namespace xbe
