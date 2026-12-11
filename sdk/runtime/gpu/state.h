#pragma once
#include <array>
#include <cstdint>
#include <memory>
#include <vector>

#include "gpu/render_states.h"

// Everything the title handed to the XDK Direct3D API, as the API defines it. The renderer translates
// this to D3D12; nothing here models the console's GPU.
namespace gpu {

// D3DRS indices of the XDK the title links, from its layout (render_states.h: xdk/<build>/layout.toml, keys RS_*). Simple
// states end at kRsDeferredFirst, deferred at kRsComplexFirst, complex at kRsMax, named one by one by the library's
// g_ComplexRenderStateFunctionTable. A state the XDK lacks (SampleAlpha: 4432 has none, nor a PresentationInterval) is
// kRsAbsent: never an index, so test it with RsPresent first.
enum : uint32_t {
    kRsDeferredFirst = XDK_RS_DeferredFirst,
    kRsFogEnable = XDK_RS_FogEnable,
    kRsFogTableMode = XDK_RS_FogTableMode,
    kRsFogStart = XDK_RS_FogStart,
    kRsFogEnd = XDK_RS_FogEnd,
    kRsFogDensity = XDK_RS_FogDensity,
    kRsRangeFogEnable = XDK_RS_RangeFogEnable,
    kRsWrap0 = XDK_RS_Wrap0,
    kRsLighting = XDK_RS_Lighting,
    kRsSpecularEnable = XDK_RS_SpecularEnable,
    kRsLocalViewer = XDK_RS_LocalViewer,
    kRsColorVertex = XDK_RS_ColorVertex,
    kRsSpecularMaterialSource = XDK_RS_SpecularMaterialSource,
    kRsDiffuseMaterialSource = XDK_RS_DiffuseMaterialSource,
    kRsAmbientMaterialSource = XDK_RS_AmbientMaterialSource,
    kRsEmissiveMaterialSource = XDK_RS_EmissiveMaterialSource,
    kRsAmbient = XDK_RS_Ambient,
    kRsPointSize = XDK_RS_PointSize,
    kRsPointSizeMin = XDK_RS_PointSizeMin,
    kRsPointSpriteEnable = XDK_RS_PointSpriteEnable,
    kRsPointScaleEnable = XDK_RS_PointScaleEnable,
    kRsPointScaleA = XDK_RS_PointScaleA,
    kRsPointScaleB = XDK_RS_PointScaleB,
    kRsPointScaleC = XDK_RS_PointScaleC,
    kRsPointSizeMax = XDK_RS_PointSizeMax,
    kRsComplexFirst = XDK_RS_ComplexFirst,
    kRsPsTextureModes = XDK_RS_PsTextureModes,
    kRsVertexBlend = XDK_RS_VertexBlend,
    kRsFogColor = XDK_RS_FogColor,
    kRsFillMode = XDK_RS_FillMode,
    kRsBackFillMode = XDK_RS_BackFillMode,
    kRsTwoSidedLighting = XDK_RS_TwoSidedLighting,
    kRsNormalizeNormals = XDK_RS_NormalizeNormals,
    kRsZEnable = XDK_RS_ZEnable,
    kRsStencilEnable = XDK_RS_StencilEnable,
    kRsStencilFail = XDK_RS_StencilFail,
    kRsFrontFace = XDK_RS_FrontFace,
    kRsCullMode = XDK_RS_CullMode,
    kRsTextureFactor = XDK_RS_TextureFactor,
    kRsZBias = XDK_RS_ZBias,
    kRsLogicOp = XDK_RS_LogicOp,
    kRsEdgeAntiAlias = XDK_RS_EdgeAntiAlias,
    kRsMultiSampleAntiAlias = XDK_RS_MultiSampleAntiAlias,
    kRsMultiSampleMask = XDK_RS_MultiSampleMask,
    kRsMultiSampleMode = XDK_RS_MultiSampleMode,
    kRsMultiSampleRenderTargetMode = XDK_RS_MultiSampleRenderTargetMode,
    kRsShadowFunc = XDK_RS_ShadowFunc,
    kRsLineWidth = XDK_RS_LineWidth,
    kRsDxt1NoiseEnable = XDK_RS_Dxt1NoiseEnable,
    kRsYuvEnable = XDK_RS_YuvEnable,
    kRsOcclusionCullEnable = XDK_RS_OcclusionCullEnable,
    kRsStencilCullEnable = XDK_RS_StencilCullEnable,
    kRsRopZCmpAlwaysRead = XDK_RS_RopZCmpAlwaysRead,
    kRsRopZRead = XDK_RS_RopZRead,
    kRsDoNotCullUncompressed = XDK_RS_DoNotCullUncompressed,
    kRsSampleAlpha = XDK_RS_SampleAlpha,
    kRsMax = XDK_RS_Max,
};
constexpr uint32_t kRsAbsent = 0xFFFFFFFFu;
constexpr bool RsPresent(uint32_t rs) { return rs != kRsAbsent; }
// every index the host uses is inside rs[], and the one a title may lack is checked before it is used
constexpr uint32_t kRsAll[] = {
    kRsFogEnable, kRsFogTableMode, kRsFogStart, kRsFogEnd, kRsFogDensity, kRsRangeFogEnable, kRsWrap0, kRsLighting,
    kRsSpecularEnable, kRsLocalViewer, kRsColorVertex, kRsSpecularMaterialSource, kRsDiffuseMaterialSource,
    kRsAmbientMaterialSource, kRsEmissiveMaterialSource, kRsAmbient, kRsPointSize, kRsPointSizeMin,
    kRsPointSpriteEnable, kRsPointScaleEnable, kRsPointScaleA, kRsPointScaleB, kRsPointScaleC, kRsPointSizeMax,
    kRsPsTextureModes, kRsVertexBlend, kRsFogColor, kRsFillMode, kRsBackFillMode, kRsTwoSidedLighting,
    kRsNormalizeNormals, kRsZEnable, kRsStencilEnable, kRsStencilFail, kRsFrontFace, kRsCullMode, kRsTextureFactor,
    kRsZBias, kRsLogicOp, kRsEdgeAntiAlias, kRsMultiSampleAntiAlias, kRsMultiSampleMask, kRsMultiSampleMode,
    kRsMultiSampleRenderTargetMode, kRsShadowFunc, kRsLineWidth, kRsDxt1NoiseEnable, kRsYuvEnable,
    kRsOcclusionCullEnable, kRsStencilCullEnable, kRsRopZCmpAlwaysRead, kRsRopZRead, kRsDoNotCullUncompressed,
};
constexpr bool RsAllInRange() {
    for (uint32_t rs : kRsAll)
        if (rs >= kRsMax) return false;
    return true;
}
static_assert(RsAllInRange(), "an RS_* key of the layout is not below RS_Max");
static_assert(!RsPresent(kRsSampleAlpha) || kRsSampleAlpha < kRsMax, "RS_SampleAlpha is not below RS_Max");
static_assert(kRsDeferredFirst <= kRsComplexFirst && kRsComplexFirst < kRsMax, "RS_DeferredFirst, RS_ComplexFirst, RS_Max out of order");

// Simple render states reach the API as (method, value) pairs; the method is the key the XDK's own
// D3DSIMPLERENDERSTATEENCODE table assigns to each state.
enum : uint32_t {
    kMAlphaTestEnable = 0x300,
    kMBlendEnable = 0x304,
    kMDitherEnable = 0x310,
    kMAlphaFunc = 0x33C,
    kMAlphaRef = 0x340,
    kMSrcBlend = 0x344,
    kMDestBlend = 0x348,
    kMBlendColor = 0x34C,
    kMBlendOp = 0x350,
    kMZFunc = 0x354,
    kMColorWriteEnable = 0x358,
    kMZWriteEnable = 0x35C,
    kMStencilWriteMask = 0x360,
    kMStencilFunc = 0x364,
    kMStencilRef = 0x368,
    kMStencilMask = 0x36C,
    kMStencilZFail = 0x374,
    kMStencilPass = 0x378,
    kMShadeMode = 0x37C,
    kMSolidOffsetEnable = 0x338,
    kMSlopeScale = 0x384,
    kMDepthOffset = 0x388,
    kMPsAlphaInputs = 0x260,     // 8
    kMPsFinalAbcd = 0x288,
    kMPsFinalEfgh = 0x28C,
    kMPsConstant0 = 0xA60,       // 8
    kMPsConstant1 = 0xA80,       // 8
    kMPsAlphaOutputs = 0xAA0,    // 8
    kMPsRgbInputs = 0xAC0,       // 8
    kMPsCompareMode = 0x17F8,
    kMPsFinalConstant0 = 0x1E20,
    kMPsFinalConstant1 = 0x1E24,
    kMPsRgbOutputs = 0x1E40,     // 8
    kMPsCombinerCount = 0x1E60,
    kMPsDotMapping = 0x1E74,
    kMPsInputTexture = 0x1E78,
    kMDepthClipControl = 0x1D78,
};

// texture stage state indices
enum : uint32_t {
    kTssAddressU = 0, kTssAddressV, kTssAddressW, kTssMagFilter, kTssMinFilter, kTssMipFilter, kTssMipLodBias,
    kTssMaxMipLevel, kTssMaxAnisotropy, kTssColorKeyOp, kTssColorSign, kTssAlphaKill, kTssColorOp, kTssColorArg0,
    kTssColorArg1, kTssColorArg2, kTssAlphaOp, kTssAlphaArg0, kTssAlphaArg1, kTssAlphaArg2, kTssResultArg,
    kTssTextureTransformFlags, kTssBumpEnvMat00, kTssBumpEnvMat01, kTssBumpEnvMat11, kTssBumpEnvMat10,
    kTssBumpEnvLScale, kTssBumpEnvLOffset, kTssTexCoordIndex, kTssBorderColor, kTssColorKeyColor, kTssCount = 32
};

struct VertexShader {
    uint32_t handle = 0;       // guest handle, record address | 1
    std::vector<uint32_t> decl;
    std::vector<uint32_t> program;  // 4 dwords per instruction
    uint32_t program_type = 0;      // 0x2078 vertex, 0x7378 state, 0x7778 read/write
    uint64_t hash = 0;
    // stream layout parsed from the declaration: register -> stream, offset, type
    struct Input {
        int stream = -1;
        uint32_t offset = 0;
        uint32_t type = 0;  // D3DVSDT
    };
    std::array<Input, 16> inputs{};
    std::array<uint32_t, 16> stream_stride{};  // bytes consumed per stream by the declaration
    std::vector<std::pair<uint32_t, std::array<float, 4>>> constants;  // D3DVSD_CONST tokens
};

struct PixelShader {
    uint32_t handle = 0;
    uint32_t def[0xF0 / 4] = {};  // D3DPIXELSHADERDEF
};

struct Viewport {
    uint32_t x = 0, y = 0, w = 640, h = 480;
    float min_z = 0, max_z = 1;
};

struct Surface {
    uint32_t header = 0;  // guest D3DSurface
    uint32_t data = 0, format = 0, size = 0;
};

struct State {
    std::array<uint32_t, 0x800> simple{};  // simple render states indexed by method / 4
    std::array<uint32_t, kRsMax> rs{};     // deferred and complex render states by D3DRS
    std::array<std::array<uint32_t, kTssCount>, 4> tss{};
    std::array<uint32_t, 4> textures{};    // guest D3DBaseTexture pointers
    std::array<uint32_t, 4> palettes{};    // guest D3DPalette pointers, the colours of the stage's P8 texture
    struct Stream {
        uint32_t vb = 0;  // guest D3DVertexBuffer
        uint32_t stride = 0;
    };
    std::array<Stream, 16> streams{};
    uint32_t index_buffer = 0, index_data = 0, base_vertex = 0;
    uint32_t vs_handle = 0;  // programmable when bit 0 set, otherwise an FVF
    std::shared_ptr<VertexShader> vs;
    std::shared_ptr<PixelShader> ps;
    std::array<std::array<float, 4>, 192> vsc{};  // hardware order: D3D register + 96
    std::array<std::array<float, 4>, 16> psc{};
    Viewport viewport;
    Surface rt, zs;
    uint32_t scissor_count = 0;
    std::array<uint32_t, 4 * 8> scissors{};
    // fixed function
    std::array<std::array<float, 16>, 512> transforms{};  // by D3DTRANSFORMSTATETYPE
    std::array<float, 17> material{};
    std::array<std::array<uint32_t, 26>, 8> lights{};  // D3DLIGHT8
    uint32_t light_enable = 0;                         // bit per light
    float ss_offset_x = 0, ss_offset_y = 0;
    float zscale = 16777215.0f;  // depth buffer units per 1.0
    // set by a game (d3d::SetScreenHud) in order with its draws: how it wants the 2D of the draws that follow placed. 0 is the usual;
    // what other values mean is the game's (gpu::ScreenSpacePlace is given the draw's state, and reads it there).
    uint32_t screen_hud = 0;
};

}  // namespace gpu
