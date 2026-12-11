#pragma once
// The picture an XBE carries for the Xbox dashboard: its $$XTIMAGE section, an XPR0 resource (a 128x128 DXT1 picture in the games seen so
// far). A game may use it as its menu picture and window icon (GameInfo::picture_from_xbe_icon). Decoding is for the first start: nothing
// here runs per frame, and nothing here ends the run: every refusal is a false and a reason, and the game goes on with no picture.
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace xbe {

struct IconPicture {
    uint32_t width = 0, height = 0;
    std::vector<uint8_t> rgba;  // rows packed, 4 bytes a texel
};

// An XPR0 resource: 'XPR0', the total size (+4), the size of the header (+8, where the pixels start; 0x800 in a dashboard icon), the texture's
// format dword at +0x18 (D3DPixelContainer's Format: 2D in bits 4 to 7, the D3DFORMAT in bits 8 to 15, log2 of the width from bit 20 and of
// the height from bit 24). The formats read are the compressed ones, DXT1, DXT3 and DXT5 (not swizzled); another is refused.
bool DecodeXpr0(const uint8_t* data, size_t size, IconPicture& out, std::string& why);

// the XBE's $$XTIMAGE section decoded
bool DashboardIcon(const std::vector<uint8_t>& xbe, IconPicture& out, std::string& why);

// the XBE's dashboard icon as a PNG at `png`, written whole or not at all (a file that is there is not read or touched: the caller asks for
// a missing one)
bool WriteDashboardIcon(const std::vector<uint8_t>& xbe, const std::filesystem::path& png, std::string& why);

}  // namespace xbe
