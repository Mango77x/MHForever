#include "runtime/gs/gs_gpu_renderer.h"
#include "runtime/gs/ps2_gs_common.h"
#include "runtime/gs/ps2_gs_memory.h"

#include "gs_gl_api.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bitset>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <unordered_map>

namespace
{
    constexpr uint32_t kPages = 512u;
    constexpr uint32_t kNoDepth = 0xFFFFFFFFu;
    // Depth is kept as a float over this range: every 24-bit value is exact, and what is nearer (2D is drawn at the
    // very front, 0xFFFFFFFF) is the front.
    constexpr double kDepthRange = 16777216.0;

    struct Vertex
    {
        float x, y, z;
        uint8_t rgba[4];
        float s, t, q;
        float fog;
        float bounds[4]; // sprites: the texels they cover, so that filtering does not reach their neighbours
    };

    // All that decides how a run of triangles is drawn. Compared as bytes: always zeroed first.
    struct State
    {
        uint32_t fbp, fbw, fpsm, zbp;
        uint32_t texture;
        float texW, texH;
        float regionMin[2], regionMax[2];
        uint32_t alpha, fix;
        uint16_t scissor[4];
        uint8_t colorMask;
        uint8_t blend, pabe, fba;
        uint8_t depthWrite, depthTest;
        uint8_t alphaTest, alphaMode, alphaRef, alphaFail;
        uint8_t textured, tfx, tcc, linear;
        uint8_t wrap[2];
        uint8_t fog, fogColor[3];
    };

    struct Run
    {
        State state;
        uint32_t first = 0;
        uint32_t count = 0;
    };

    struct Target
    {
        uint32_t fbp = 0, fbw = 0, psm = 0;
        uint32_t width = 0, height = 0; // in the console's pixels
        GLuint texture = 0, framebuffer = 0;
        uint32_t attachedDepth = 0;
        // Local memory holds something newer for all of it: loaded before it is next drawn or shown.
        bool stale = true;
    };

    struct Depth
    {
        uint32_t width = 0, height = 0;
        GLuint texture = 0;
    };

    struct TextureKey
    {
        uint32_t tbp, tbw, psm, width, height, texa;
        uint64_t palette;
        bool operator==(const TextureKey &) const = default;
    };
    struct TextureKeyHash
    {
        size_t operator()(const TextureKey &key) const
        {
            uint64_t h = key.palette ^ 0x9E3779B97F4A7C15ull;
            for (const uint32_t v : {key.tbp, key.tbw, key.psm, key.width, key.height, key.texa})
                h = (h ^ v) * 0xD6E8FEB86659FD93ull, h ^= h >> 32;
            return static_cast<size_t>(h);
        }
    };
    // Where a texture of the game's memory was last found, and what it held then.
    struct TextureSlot
    {
        uint64_t checked = 0; // the write count of its pages when its content was hashed
        uint64_t content = 0;
        uint64_t frame = 0;
    };
    struct TextureImage
    {
        GLuint texture = 0;
        uint64_t frame = 0;
    };

    const char *kVertexShader = R"(#version 330 core
layout(location = 0) in vec3 position;
layout(location = 1) in vec4 color;
layout(location = 2) in vec3 stq;
layout(location = 3) in float fog;
layout(location = 4) in vec4 bounds;
uniform vec2 targetSize;
out vec4 vColor;
out vec3 vStq;
out float vFog;
flat out vec4 vBounds;
void main()
{
    vColor = color;
    vStq = stq;
    vFog = fog;
    vBounds = bounds;
    gl_Position = vec4(position.xy * 2.0 / targetSize - 1.0, position.z * 2.0 - 1.0, 1.0);
}
)";

    const char *kFragmentShader = R"(#version 330 core
in vec4 vColor;
in vec3 vStq;
in float vFog;
flat in vec4 vBounds;
layout(location = 0, index = 0) out vec4 outColor;
layout(location = 0, index = 1) out vec4 outFactor;
uniform sampler2D image;
uniform vec2 textureSize_;
uniform vec4 region;      // clamped region: min u, min v, max u, max v (texels)
uniform ivec2 wrap;       // 0 repeat, 1 clamp, 2 region clamp, 3 region repeat
uniform int linear;
uniform int textured;
uniform int function;     // 0 modulate, 1 decal, 2 highlight, 3 highlight2
uniform int textureAlpha;
uniform int fogged;
uniform vec3 fogColor;
uniform ivec3 alphaTest;  // mode (GS ATST), reference, 1 keeps what fails instead of what passes
uniform vec4 source;      // what the source is multiplied by: x + y * As/128 ; z: As/128 is at most 1 ; w: fixed, -1 for As
uniform int perPixelBlend;
uniform int forceAlpha;

float regionRepeat(float coordinate, float mask, float fixedBits)
{
    return float((int(floor(coordinate)) & int(mask)) | int(fixedBits));
}

vec4 regionTexel(vec2 at)
{
    vec2 c = floor(at);
    if (wrap.x == 3) c.x = regionRepeat(c.x, region.x, region.z);
    else if (wrap.x == 2) c.x = clamp(c.x, region.x, region.z);
    else if (wrap.x == 1) c.x = clamp(c.x, 0.0, textureSize_.x - 1.0);
    if (wrap.y == 3) c.y = regionRepeat(c.y, region.y, region.w);
    else if (wrap.y == 2) c.y = clamp(c.y, region.y, region.w);
    else if (wrap.y == 1) c.y = clamp(c.y, 0.0, textureSize_.y - 1.0);
    return texelFetch(image, ivec2(mod(c, textureSize_)), 0);
}

vec4 sampleImage()
{
    float q = abs(vStq.z) < 1e-30 ? 1.0 : abs(vStq.z);
    vec2 uv = vStq.xy / q * textureSize_;
    if (vBounds.z > vBounds.x) uv = clamp(uv, vBounds.xy, vBounds.zw);
    if (wrap.x == 3 || wrap.y == 3)
    {
        if (linear == 0) return regionTexel(uv);
        vec2 corner = uv - 0.5;
        vec2 f = fract(corner);
        return mix(mix(regionTexel(corner), regionTexel(corner + vec2(1.0, 0.0)), f.x),
                   mix(regionTexel(corner + vec2(0.0, 1.0)), regionTexel(corner + vec2(1.0, 1.0)), f.x), f.y);
    }
    if (wrap.x == 2) uv.x = clamp(uv.x, region.x + 0.5, region.z + 0.5);
    if (wrap.y == 2) uv.y = clamp(uv.y, region.y + 0.5, region.w + 0.5);
    return textureLod(image, uv / textureSize_, 0.0);
}

void main()
{
    vec4 c = floor(vColor + 0.01);
    if (textured != 0)
    {
        vec4 t = floor(sampleImage() * 255.0 + 0.25);
        vec4 v = c;
        if (function == 0)
        {
            c.rgb = min(floor(t.rgb * v.rgb / 128.0), 255.0);
            if (textureAlpha != 0) c.a = min(floor(t.a * v.a / 128.0), 255.0);
        }
        else if (function == 1)
        {
            c.rgb = t.rgb;
            if (textureAlpha != 0) c.a = t.a;
        }
        else
        {
            c.rgb = min(floor(t.rgb * v.rgb / 128.0) + v.a, 255.0);
            if (textureAlpha != 0) c.a = function == 2 ? min(t.a + v.a, 255.0) : t.a;
        }
    }
    bool pass = true;
    float reference = float(alphaTest.y);
    if (alphaTest.x == 0) pass = false;
    else if (alphaTest.x == 2) pass = c.a < reference;
    else if (alphaTest.x == 3) pass = c.a <= reference;
    else if (alphaTest.x == 4) pass = c.a == reference;
    else if (alphaTest.x == 5) pass = c.a >= reference;
    else if (alphaTest.x == 6) pass = c.a > reference;
    else if (alphaTest.x == 7) pass = c.a != reference;
    if (pass == (alphaTest.z != 0)) discard;

    if (fogged != 0) c.rgb = floor(mix(fogColor, c.rgb, clamp(vFog / 255.0, 0.0, 1.0)));

    float k = (source.w < 0.0 ? c.a : source.w) / 128.0;
    if (source.z != 0.0) k = min(k, 1.0);
    float multiplier = max(source.x + source.y * k, 0.0);
    if (perPixelBlend != 0 && c.a < 128.0) { multiplier = 1.0; k = 1.0; }
    float a = c.a;
    if (forceAlpha != 0 && a < 128.0) a += 128.0;
    outColor = vec4(c.rgb / 255.0 * multiplier, a / 255.0);
    outFactor = vec4(min(k, 1.0));
}
)";

    GLuint compile(GLenum type, const char *source)
    {
        const GLuint shader = ps2_gl::CreateShader(type);
        ps2_gl::ShaderSource(shader, 1, &source, nullptr);
        ps2_gl::CompileShader(shader);
        GLint ok = 0;
        ps2_gl::GetShaderiv(shader, GL_COMPILE_STATUS, &ok);
        if (!ok)
        {
            char log[2048] = {};
            ps2_gl::GetShaderInfoLog(shader, sizeof(log) - 1, nullptr, log);
            std::fprintf(stderr, "[gsgl] shader: %s\n", log);
        }
        return shader;
    }

    // The block a texel of each format is in, inside its page (GS User's Manual, "Block arrangement in a page").
    constexpr uint8_t kBlocks32[4][8] = {{0, 1, 4, 5, 16, 17, 20, 21}, {2, 3, 6, 7, 18, 19, 22, 23}, {8, 9, 12, 13, 24, 25, 28, 29}, {10, 11, 14, 15, 26, 27, 30, 31}};
    constexpr uint8_t kBlocks16[8][4] = {{0, 2, 8, 10}, {1, 3, 9, 11}, {4, 6, 12, 14}, {5, 7, 13, 15}, {16, 18, 24, 26}, {17, 19, 25, 27}, {20, 22, 28, 30}, {21, 23, 29, 31}};
    constexpr uint8_t kBlocks16S[8][4] = {{0, 2, 16, 18}, {1, 3, 17, 19}, {8, 10, 24, 26}, {9, 11, 25, 27}, {4, 6, 20, 22}, {5, 7, 21, 23}, {12, 14, 28, 30}, {13, 15, 29, 31}};

    struct Layout
    {
        uint32_t blockW, blockH, pageW, pageH;
        const uint8_t *blocks;
        uint32_t across;
    };

    Layout layoutOf(uint32_t psm)
    {
        switch (psm)
        {
        case GS_PSM_CT16:
            return {16, 8, 64, 64, &kBlocks16[0][0], 4};
        case GS_PSM_CT16S:
            return {16, 8, 64, 64, &kBlocks16S[0][0], 4};
        case GS_PSM_T8:
            return {16, 16, 128, 64, &kBlocks32[0][0], 8};
        case GS_PSM_T4:
            return {32, 16, 128, 128, &kBlocks16[0][0], 4};
        default:
            return {8, 8, 64, 32, &kBlocks32[0][0], 8};
        }
    }

    using ReadFn = uint32_t (*)(uint8_t *, uint32_t, uint32_t, uint32_t, uint32_t);

    class GlRenderer final : public GSGpuRenderer
    {
    public:
        GlRenderer(int scale, std::function<void()> attach) : m_scale(std::clamp(scale, 1, 10)), m_wantedScale(m_scale), m_attach(std::move(attach)) {}

        void Initialize(uint8_t *vram, uint32_t vramSize) override
        {
            m_vram = vram;
            m_vramSize = vramSize;
            MemoryWritten(0, kPages);
        }

        void Draw(const GSPrimitiveBatch &batch, const uint32_t *palette, uint64_t paletteKey) override;
        void Clear(const GSContext &context, uint32_t rgba) override;
        void MemoryWritten(uint32_t firstPage, uint32_t pageCount) override;
        void MemoryWanted(uint32_t firstPage, uint32_t pageCount) override;
        void Present(const GSPresentationRequest &display) override;
        void SetScale(int scale) override { m_wantedScale.store(std::clamp(scale, 1, 10)); }
        void SetTextureFilter(int filter) override { m_filter.store(filter, std::memory_order_relaxed); }
        void SetWide(float stretch) override { m_wantedNarrow.store(1.0f / std::clamp(stretch, 1.0f, 3.0f)); }
        Picture Acquire() override;

    private:
        void setUp();
        Target &target(uint32_t fbp, uint32_t fbw, uint32_t psm, uint32_t height);
        Depth &depth(uint32_t zbp, uint32_t width, uint32_t height);
        void loadTarget(Target &target);
        void storeTarget(Target &target);
        void flush();
        bool wasDrawn(uint32_t tbp) const;
        GLuint texture(const GSDrawState &state, const uint32_t *palette, uint64_t paletteKey);
        uint64_t writesOf(uint32_t tbp, uint32_t tbw, uint32_t psm, uint32_t width, uint32_t height, bool &drawn) const;
        uint64_t hashOf(uint32_t tbp, uint32_t tbw, uint32_t psm, uint32_t width, uint32_t height) const;
        void pagesOf(const Target &t, uint32_t &first, uint32_t &count) const
        {
            first = t.fbp % kPages;
            count = std::min(kPages, t.fbw * ((t.height + (t.psm == GS_PSM_CT16 || t.psm == GS_PSM_CT16S ? 63u : 31u)) / (t.psm == GS_PSM_CT16 || t.psm == GS_PSM_CT16S ? 64u : 32u)));
        }
        GLuint makeTexture(GLenum internal, uint32_t width, uint32_t height, GLenum format, GLenum type) const
        {
            GLuint id = 0;
            ps2_gl::GenTextures(1, &id);
            ps2_gl::BindTexture(GL_TEXTURE_2D, id);
            ps2_gl::TexImage2D(GL_TEXTURE_2D, 0, static_cast<GLint>(internal), static_cast<GLsizei>(width), static_cast<GLsizei>(height), 0, format, type, nullptr);
            ps2_gl::TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
            ps2_gl::TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            ps2_gl::TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            ps2_gl::TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            ps2_gl::TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            return id;
        }
        void warn(const char *what)
        {
            if (m_warned[what]++ == 0)
                std::fprintf(stderr, "[gsgl] not exact yet: %s\n", what);
        }
        static ReadFn reader(uint32_t psm);
        uint32_t toRgba(uint32_t raw, uint32_t psm, const GSTexaReg &texa) const;

        uint8_t *m_vram = nullptr;
        uint32_t m_vramSize = 0;
        int m_scale;
        std::atomic<int> m_wantedScale;
        std::atomic<int> m_filter{0};
        float m_narrow = 1.0f; // what the width of 2D is multiplied by
        std::atomic<float> m_wantedNarrow{1.0f};
        std::function<void()> m_attach;
        bool m_ready = false;

        std::vector<Vertex> m_vertices;
        std::vector<Run> m_runs;
        std::map<uint32_t, Target> m_targets; // by frame base page
        std::map<uint32_t, Depth> m_depths;   // by depth base page
        std::array<uint64_t, kPages> m_pageWrites{};
        uint64_t m_writes = 1;
        std::bitset<kPages> m_drawnPages; // drawn on the card since local memory last held them
        std::unordered_map<TextureKey, TextureSlot, TextureKeyHash> m_slots;
        std::unordered_map<uint64_t, TextureImage> m_images;
        std::vector<uint32_t> m_pixels;
        // The last texture asked for: most primitives repeat it.
        GSTex0Reg m_lastTex0{};
        uint64_t m_lastPalette = 0, m_lastWrites = 0;
        GLuint m_lastTexture = 0;

        GLuint m_program = 0, m_vertexArray = 0, m_vertexBuffer = 0, m_samplers[2][2][2]{};
        GLuint m_loadTexture = 0, m_loadFramebuffer = 0, m_storeTexture = 0, m_storeFramebuffer = 0;
        uint32_t m_storeWidth = 0, m_storeHeight = 0;
        std::map<std::string, GLint> m_uniforms;
        std::map<std::string, int> m_warned;
        uint64_t m_frame = 1;
        uint64_t m_statRuns = 0, m_statVertices = 0, m_statDecoded = 0, m_statHashed = 0, m_statStores = 0, m_statLoads = 0;

        struct Front
        {
            GLuint texture = 0, framebuffer = 0;
            uint32_t width = 0, height = 0;
            GLsync fence = nullptr;
            uint64_t serial = 0;
        };
        std::mutex m_frontMutex;
        std::array<Front, 4> m_fronts;
        int m_newest = -1, m_shown = -1;
        uint64_t m_serial = 0;
    };

    ReadFn GlRenderer::reader(uint32_t psm)
    {
        switch (psm)
        {
        case GS_PSM_CT32: return GSMem::ReadCT32;
        case GS_PSM_CT24: return GSMem::ReadCT24;
        case GS_PSM_CT16: return GSMem::ReadCT16;
        case GS_PSM_CT16S: return GSMem::ReadCT16S;
        case GS_PSM_T8: return GSMem::ReadP8;
        case GS_PSM_T4: return GSMem::ReadP4;
        case GS_PSM_T8H: return GSMem::ReadP8H;
        case GS_PSM_T4HL: return GSMem::ReadP4HL;
        case GS_PSM_T4HH: return GSMem::ReadP4HH;
        case GS_PSM_Z32: return GSMem::ReadZ32;
        case GS_PSM_Z24: return GSMem::ReadZ24;
        case GS_PSM_Z16: return GSMem::ReadZ16;
        case GS_PSM_Z16S: return GSMem::ReadZ16S;
        default: return nullptr;
        }
    }

    uint32_t GlRenderer::toRgba(uint32_t raw, uint32_t psm, const GSTexaReg &texa) const
    {
        switch (psm)
        {
        case GS_PSM_CT24:
        case GS_PSM_Z24:
            raw &= 0xFFFFFFu;
            return raw | (texa.aem && raw == 0u ? 0u : static_cast<uint32_t>(texa.ta0) << 24);
        case GS_PSM_CT16:
        case GS_PSM_CT16S:
        case GS_PSM_Z16:
        case GS_PSM_Z16S:
        {
            const uint32_t rgb = ((raw & 0x1Fu) << 3) | ((raw & 0x3E0u) << 6) | ((raw & 0x7C00u) << 9);
            const uint32_t a = (raw & 0x8000u) != 0u ? texa.ta1 : (texa.aem && raw == 0u ? 0u : texa.ta0);
            return rgb | (a << 24);
        }
        default:
            return raw;
        }
    }

    void GlRenderer::setUp()
    {
        m_ready = true;
        if (m_attach)
            m_attach();
        std::fprintf(stderr, "[gsgl] %s, scale %d\n", reinterpret_cast<const char *>(ps2_gl::GetString(GL_RENDERER)), m_scale);
        const GLuint vertex = compile(GL_VERTEX_SHADER, kVertexShader), fragment = compile(GL_FRAGMENT_SHADER, kFragmentShader);
        m_program = ps2_gl::CreateProgram();
        ps2_gl::AttachShader(m_program, vertex);
        ps2_gl::AttachShader(m_program, fragment);
        ps2_gl::LinkProgram(m_program);
        GLint ok = 0;
        ps2_gl::GetProgramiv(m_program, GL_LINK_STATUS, &ok);
        if (!ok)
        {
            char log[2048] = {};
            ps2_gl::GetProgramInfoLog(m_program, sizeof(log) - 1, nullptr, log);
            std::fprintf(stderr, "[gsgl] link: %s\n", log);
        }
        for (const char *name : {"targetSize", "textureSize_", "region", "wrap", "linear", "textured", "function", "textureAlpha", "fogged", "fogColor",
                                 "alphaTest", "source", "perPixelBlend", "forceAlpha", "image"})
            m_uniforms[name] = ps2_gl::GetUniformLocation(m_program, name);
        ps2_gl::GenVertexArrays(1, &m_vertexArray);
        ps2_gl::BindVertexArray(m_vertexArray);
        ps2_gl::GenBuffers(1, &m_vertexBuffer);
        ps2_gl::BindBuffer(GL_ARRAY_BUFFER, m_vertexBuffer);
        const auto attribute = [](GLuint index, GLint size, GLenum type, size_t offset)
        {
            ps2_gl::EnableVertexAttribArray(index);
            ps2_gl::VertexAttribPointer(index, size, type, GL_FALSE, sizeof(Vertex), reinterpret_cast<const void *>(offset));
        };
        attribute(0, 3, GL_FLOAT, offsetof(Vertex, x));
        attribute(1, 4, GL_UNSIGNED_BYTE, offsetof(Vertex, rgba));
        attribute(2, 3, GL_FLOAT, offsetof(Vertex, s));
        attribute(3, 1, GL_FLOAT, offsetof(Vertex, fog));
        attribute(4, 4, GL_FLOAT, offsetof(Vertex, bounds));
        for (int linear = 0; linear < 2; ++linear)
            for (int u = 0; u < 2; ++u)
                for (int v = 0; v < 2; ++v)
                {
                    GLuint &sampler = m_samplers[linear][u][v];
                    ps2_gl::GenSamplers(1, &sampler);
                    ps2_gl::SamplerParameteri(sampler, GL_TEXTURE_MIN_FILTER, linear ? GL_LINEAR : GL_NEAREST);
                    ps2_gl::SamplerParameteri(sampler, GL_TEXTURE_MAG_FILTER, linear ? GL_LINEAR : GL_NEAREST);
                    ps2_gl::SamplerParameteri(sampler, GL_TEXTURE_WRAP_S, u ? GL_CLAMP_TO_EDGE : GL_REPEAT);
                    ps2_gl::SamplerParameteri(sampler, GL_TEXTURE_WRAP_T, v ? GL_CLAMP_TO_EDGE : GL_REPEAT);
                }
        ps2_gl::Disable(GL_CULL_FACE);
        ps2_gl::Disable(GL_DITHER);
    }

    Target &GlRenderer::target(uint32_t fbp, uint32_t fbw, uint32_t psm, uint32_t height)
    {
        Target &t = m_targets[fbp];
        const uint32_t width = std::max(fbw, 1u) * 64u;
        height = std::max(height, 1u);
        if (t.texture && t.fbw == fbw && t.height >= height)
        {
            t.psm = psm;
            return t;
        }
        // New, or taller than it was: what is there now comes from local memory.
        if (t.texture)
        {
            flush();
            storeTarget(t);
            ps2_gl::DeleteTextures(1, &t.texture);
            ps2_gl::DeleteFramebuffers(1, &t.framebuffer);
            height = t.fbw == fbw ? std::max(height, t.height) : height;
        }
        t = Target{};
        t.fbp = fbp;
        t.fbw = fbw;
        t.psm = psm;
        t.width = width;
        t.height = height;
        t.texture = makeTexture(GL_RGBA8, width * static_cast<uint32_t>(m_scale), height * static_cast<uint32_t>(m_scale), GL_RGBA, GL_UNSIGNED_BYTE);
        ps2_gl::GenFramebuffers(1, &t.framebuffer);
        ps2_gl::BindFramebuffer(GL_FRAMEBUFFER, t.framebuffer);
        ps2_gl::FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t.texture, 0);
        return t;
    }

    Depth &GlRenderer::depth(uint32_t zbp, uint32_t width, uint32_t height)
    {
        Depth &d = m_depths[zbp];
        if (d.texture && d.width == width && d.height == height)
            return d;
        if (d.texture)
            ps2_gl::DeleteTextures(1, &d.texture);
        for (auto &[page, t] : m_targets)
            if (t.attachedDepth == d.texture)
                t.attachedDepth = 0;
        d.width = width;
        d.height = height;
        d.texture = makeTexture(GL_DEPTH_COMPONENT32F, width * static_cast<uint32_t>(m_scale), height * static_cast<uint32_t>(m_scale), GL_DEPTH_COMPONENT, GL_FLOAT);
        // Farthest, until the game clears it itself.
        GLuint framebuffer = 0;
        ps2_gl::GenFramebuffers(1, &framebuffer);
        ps2_gl::BindFramebuffer(GL_FRAMEBUFFER, framebuffer);
        ps2_gl::FramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, d.texture, 0);
        ps2_gl::DrawBuffer(GL_NONE);
        ps2_gl::Disable(GL_SCISSOR_TEST);
        ps2_gl::DepthMask(GL_TRUE);
        ps2_gl::ClearDepth(0.0);
        ps2_gl::Clear(GL_DEPTH_BUFFER_BIT);
        ps2_gl::DeleteFramebuffers(1, &framebuffer);
        return d;
    }

    // What local memory holds, into the target (stretched to its scale).
    void GlRenderer::loadTarget(Target &t)
    {
        t.stale = false;
        const ReadFn read = reader(t.psm);
        if (!read || !m_vram)
            return;
        ++m_statLoads;
        const GSTexaReg texa{0x80, false, 0x80};
        m_pixels.resize(static_cast<size_t>(t.width) * t.height);
        for (uint32_t y = 0; y < t.height; ++y)
            for (uint32_t x = 0; x < t.width; ++x)
                m_pixels[static_cast<size_t>(y) * t.width + x] = toRgba(read(m_vram, t.fbp * 32u, t.fbw, x, y), t.psm, texa);
        if (!m_loadFramebuffer)
            ps2_gl::GenFramebuffers(1, &m_loadFramebuffer);
        const GLuint source = makeTexture(GL_RGBA8, t.width, t.height, GL_RGBA, GL_UNSIGNED_BYTE);
        ps2_gl::TexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, static_cast<GLsizei>(t.width), static_cast<GLsizei>(t.height), GL_RGBA, GL_UNSIGNED_BYTE, m_pixels.data());
        ps2_gl::BindFramebuffer(GL_READ_FRAMEBUFFER, m_loadFramebuffer);
        ps2_gl::FramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, source, 0);
        ps2_gl::BindFramebuffer(GL_DRAW_FRAMEBUFFER, t.framebuffer);
        ps2_gl::Disable(GL_SCISSOR_TEST);
        ps2_gl::BlitFramebuffer(0, 0, static_cast<GLint>(t.width), static_cast<GLint>(t.height), 0, 0, static_cast<GLint>(t.width) * m_scale,
                          static_cast<GLint>(t.height) * m_scale, GL_COLOR_BUFFER_BIT, GL_LINEAR);
        ps2_gl::DeleteTextures(1, &source);
    }

    // What was drawn into the target, back into local memory (shrunk to the console's size).
    void GlRenderer::storeTarget(Target &t)
    {
        uint32_t first = 0, count = 0;
        pagesOf(t, first, count);
        bool any = false;
        for (uint32_t i = 0; i < count; ++i)
            any |= m_drawnPages[(first + i) % kPages];
        if (!any || t.stale || !m_vram)
            return;
        ++m_statStores;
        if (!m_storeTexture || m_storeWidth != t.width || m_storeHeight != t.height)
        {
            if (m_storeTexture)
                ps2_gl::DeleteTextures(1, &m_storeTexture);
            else
                ps2_gl::GenFramebuffers(1, &m_storeFramebuffer);
            m_storeWidth = t.width;
            m_storeHeight = t.height;
            m_storeTexture = makeTexture(GL_RGBA8, t.width, t.height, GL_RGBA, GL_UNSIGNED_BYTE);
            ps2_gl::BindFramebuffer(GL_FRAMEBUFFER, m_storeFramebuffer);
            ps2_gl::FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_storeTexture, 0);
        }
        ps2_gl::Disable(GL_SCISSOR_TEST);
        ps2_gl::BindFramebuffer(GL_READ_FRAMEBUFFER, t.framebuffer);
        ps2_gl::BindFramebuffer(GL_DRAW_FRAMEBUFFER, m_storeFramebuffer);
        ps2_gl::BlitFramebuffer(0, 0, static_cast<GLint>(t.width) * m_scale, static_cast<GLint>(t.height) * m_scale, 0, 0, static_cast<GLint>(t.width),
                          static_cast<GLint>(t.height), GL_COLOR_BUFFER_BIT, GL_LINEAR);
        ps2_gl::BindFramebuffer(GL_READ_FRAMEBUFFER, m_storeFramebuffer);
        m_pixels.resize(static_cast<size_t>(t.width) * t.height);
        ps2_gl::ReadPixels(0, 0, static_cast<GLsizei>(t.width), static_cast<GLsizei>(t.height), GL_RGBA, GL_UNSIGNED_BYTE, m_pixels.data());
        const uint32_t pageHeight = t.psm == GS_PSM_CT16 || t.psm == GS_PSM_CT16S ? 64u : 32u;
        for (uint32_t y = 0; y < t.height; ++y)
            for (uint32_t x = 0; x < t.width; ++x)
            {
                if (!m_drawnPages[(first + (y / pageHeight) * t.fbw + x / 64u) % kPages])
                    continue;
                const uint32_t p = m_pixels[static_cast<size_t>(y) * t.width + x];
                const uint32_t p16 = ((p >> 3) & 0x1Fu) | ((p >> 6) & 0x3E0u) | ((p >> 9) & 0x7C00u) | ((p >> 16) & 0x8000u);
                switch (t.psm)
                {
                case GS_PSM_CT32: GSMem::WriteCT32(m_vram, t.fbp * 32u, t.fbw, x, y, p); break;
                case GS_PSM_CT24: GSMem::WriteCT24(m_vram, t.fbp * 32u, t.fbw, x, y, p & 0xFFFFFFu); break;
                case GS_PSM_CT16: GSMem::WriteCT16(m_vram, t.fbp * 32u, t.fbw, x, y, p16); break;
                case GS_PSM_CT16S: GSMem::WriteCT16S(m_vram, t.fbp * 32u, t.fbw, x, y, p16); break;
                default: break;
                }
            }
        ++m_writes;
        for (uint32_t i = 0; i < count; ++i)
        {
            m_drawnPages[(first + i) % kPages] = false;
            m_pageWrites[(first + i) % kPages] = m_writes;
        }
    }

    void GlRenderer::MemoryWritten(uint32_t firstPage, uint32_t pageCount)
    {
        ++m_writes;
        std::bitset<kPages> written;
        for (uint32_t i = 0; i < pageCount; ++i)
        {
            const uint32_t page = (firstPage + i) % kPages;
            m_pageWrites[page] = m_writes;
            written[page] = true;
        }
        if ((written & m_drawnPages).none() && m_targets.empty())
            return;
        for (auto &[page, t] : m_targets)
        {
            uint32_t first = 0, count = 0;
            pagesOf(t, first, count);
            bool hit = false, drawn = false;
            for (uint32_t i = 0; i < count; ++i)
            {
                hit |= written[(first + i) % kPages];
                drawn |= m_drawnPages[(first + i) % kPages] && !written[(first + i) % kPages];
            }
            if (!hit)
                continue;
            // The rest of what was drawn there must survive being loaded again.
            if (drawn)
            {
                flush();
                m_drawnPages &= ~written;
                storeTarget(t);
            }
            t.stale = true;
        }
        m_drawnPages &= ~written;
    }

    void GlRenderer::MemoryWanted(uint32_t firstPage, uint32_t pageCount)
    {
        bool drawn = false;
        for (uint32_t i = 0; i < pageCount; ++i)
            drawn |= m_drawnPages[(firstPage + i) % kPages];
        if (!drawn)
            return;
        flush();
        for (auto &[page, t] : m_targets)
        {
            uint32_t first = 0, count = 0;
            pagesOf(t, first, count);
            bool hit = false;
            for (uint32_t i = 0; i < count && !hit; ++i)
                hit = ((first + i) % kPages + kPages - firstPage) % kPages < pageCount;
            if (hit)
                storeTarget(t);
        }
    }

    uint64_t GlRenderer::writesOf(uint32_t tbp, uint32_t tbw, uint32_t psm, uint32_t width, uint32_t height, bool &drawn) const
    {
        const Layout l = layoutOf(psm);
        const uint32_t stride = std::max(1u, std::max(tbw, 1u) * 64u / l.pageW);
        const uint32_t across = std::min(stride, (width + l.pageW - 1u) / l.pageW), down = (height + l.pageH - 1u) / l.pageH;
        const uint32_t spill = tbp % 32u != 0u ? 1u : 0u;
        uint64_t newest = 0;
        drawn = false;
        for (uint32_t y = 0; y < down; ++y)
            for (uint32_t x = 0; x < across + spill; ++x)
            {
                const uint32_t page = (tbp / 32u + y * stride + x) % kPages;
                newest = std::max(newest, m_pageWrites[page]);
                drawn |= m_drawnPages[page];
            }
        return newest;
    }

    uint64_t GlRenderer::hashOf(uint32_t tbp, uint32_t tbw, uint32_t psm, uint32_t width, uint32_t height) const
    {
        const Layout l = layoutOf(psm);
        const uint32_t stride = std::max(1u, std::max(tbw, 1u) * 64u / l.pageW);
        uint64_t h = 0x243F6A8885A308D3ull ^ (static_cast<uint64_t>(psm) << 40) ^ (static_cast<uint64_t>(width) << 20) ^ height;
        for (uint32_t y = 0; y < height; y += l.blockH)
            for (uint32_t x = 0; x < width; x += l.blockW)
            {
                const uint32_t inPage = l.blocks[(y % l.pageH) / l.blockH * l.across + (x % l.pageW) / l.blockW];
                const uint32_t block = (tbp + ((y / l.pageH) * stride + x / l.pageW) * 32u + inPage) & 0x3FFFu;
                uint64_t words[32];
                std::memcpy(words, m_vram + static_cast<size_t>(block) * 256u, sizeof(words));
                for (int i = 0; i < 32; i += 4)
                {
                    h = (h ^ words[i]) * 0x9E3779B97F4A7C15ull;
                    h = (h ^ (h >> 31) ^ words[i + 1]) * 0xD6E8FEB86659FD93ull;
                    h = (h ^ (h >> 29) ^ words[i + 2]) * 0xC2B2AE3D27D4EB4Full;
                    h = (h ^ (h >> 33) ^ words[i + 3]) * 0x165667B19E3779F9ull;
                }
                h ^= h >> 32;
            }
        return h;
    }

    GLuint GlRenderer::texture(const GSDrawState &state, const uint32_t *palette, uint64_t paletteKey)
    {
        const GSTex0Reg &tex = state.context.tex0;
        const uint32_t width = std::max<uint32_t>(state.textureWidth, 1u), height = std::max<uint32_t>(state.textureHeight, 1u);
        const uint32_t texa = static_cast<uint32_t>(state.texa.ta0) | (static_cast<uint32_t>(state.texa.ta1) << 8) | (state.texa.aem ? 0x10000u : 0u);
        bool drawn = false;
        uint64_t writes = writesOf(tex.tbp0, tex.tbw, tex.psm, width, height, drawn);
        if (drawn)
        {
            // It reads what was drawn: through local memory, at the console's size.
            warn("a texture read from what was drawn");
            const Layout l = layoutOf(tex.psm);
            const uint32_t stride = std::max(1u, std::max<uint32_t>(tex.tbw, 1u) * 64u / l.pageW);
            MemoryWanted(tex.tbp0 / 32u, std::min(kPages, ((height + l.pageH - 1u) / l.pageH) * stride + 1u));
            writes = writesOf(tex.tbp0, tex.tbw, tex.psm, width, height, drawn);
        }
        const TextureKey key{tex.tbp0, tex.tbw, tex.psm, width, height, palette ? 0u : texa, palette ? paletteKey : 0u};
        TextureSlot &slot = m_slots[key];
        slot.frame = m_frame;
        if (slot.checked < writes || slot.checked == 0u)
        {
            ++m_statHashed;
            slot.content = hashOf(tex.tbp0, tex.tbw, tex.psm, width, height) ^ (palette ? paletteKey * 0x9E3779B97F4A7C15ull : texa * 0xD6E8FEB86659FD93ull);
            slot.checked = writes;
        }
        TextureImage &image = m_images[slot.content];
        image.frame = m_frame;
        if (image.texture)
            return image.texture;
        const ReadFn read = reader(tex.psm);
        if (!read)
        {
            warn("a texture format");
            return 0;
        }
        ++m_statDecoded;
        m_pixels.resize(static_cast<size_t>(width) * height);
        const uint32_t tbw = std::max<uint32_t>(tex.tbw, 1u);
        for (uint32_t y = 0; y < height; ++y)
            for (uint32_t x = 0; x < width; ++x)
            {
                const uint32_t raw = read(m_vram, tex.tbp0, tbw, x, y);
                m_pixels[static_cast<size_t>(y) * width + x] = palette ? palette[raw & 0xFFu] : toRgba(raw, tex.psm, state.texa);
            }
        image.texture = makeTexture(GL_RGBA8, width, height, GL_RGBA, GL_UNSIGNED_BYTE);
        ps2_gl::TexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, static_cast<GLsizei>(width), static_cast<GLsizei>(height), GL_RGBA, GL_UNSIGNED_BYTE, m_pixels.data());
        return image.texture;
    }

    // Whether a texture at this block lies in a picture the game draws.
    bool GlRenderer::wasDrawn(uint32_t tbp) const
    {
        for (const auto &[page, t] : m_targets)
        {
            uint32_t first = 0, count = 0;
            pagesOf(t, first, count);
            if ((tbp / 32u + kPages - first) % kPages < count)
                return true;
        }
        return false;
    }

    void GlRenderer::Draw(const GSPrimitiveBatch &batch, const uint32_t *palette, uint64_t paletteKey)
    {
        if (!m_ready)
            setUp();
        const GSDrawState &s = batch.state;
        const GSContext &c = s.context;
        const uint32_t type = s.prim.type;
        const uint32_t needed = type == GS_PRIM_POINT ? 1u : type == GS_PRIM_SPRITE || type == GS_PRIM_LINE || type == GS_PRIM_LINESTRIP ? 2u : 3u;
        if (batch.vertexCount < needed || c.frame.fbw == 0u)
            return;

        State state;
        std::memset(&state, 0, sizeof(state));
        state.fbp = c.frame.fbp;
        state.fbw = c.frame.fbw;
        state.fpsm = c.frame.psm;
        const bool sixteen = c.frame.psm == GS_PSM_CT16 || c.frame.psm == GS_PSM_CT16S;
        const uint32_t whole = sixteen ? 0xF8u : 0xFFu;
        for (int i = 0; i < 4; ++i)
        {
            const uint32_t masked = (c.frame.fbmsk >> (8 * i)) & (i == 3 && sixteen ? 0x80u : whole);
            if (masked != (i == 3 && sixteen ? 0x80u : whole))
                state.colorMask |= static_cast<uint8_t>(1u << i);
        }
        if (c.frame.psm == GS_PSM_CT24)
            state.colorMask &= 7u;
        state.scissor[0] = c.scissor.x0;
        state.scissor[1] = c.scissor.y0;
        state.scissor[2] = c.scissor.x1;
        state.scissor[3] = c.scissor.y1;

        // On a wide screen the picture is stretched. The 3D was made for that; 2D is narrowed around the middle, or toward
        // its edge, unless it covers the whole width (fades, the pictures behind menus; not a movie) or shows what was drawn before.
        constexpr float kWidth = 512.0f;
        const bool wide = m_narrow < 1.0f && c.frame.fbw == 8u, fromVu = (s.dimx & ps2_gs_mark::FromVu1) != 0u;
        const float still = (s.dimx & ps2_gs_mark::Left) != 0u ? 0.0f : (s.dimx & ps2_gs_mark::Right) != 0u ? kWidth : kWidth / 2.0f;
        const auto narrowed = [&](float x) { return still + (x - still) * m_narrow; };
        if (wide && (c.scissor.x0 > 1u || c.scissor.x1 < 510u))
        {
            state.scissor[0] = static_cast<uint16_t>(std::max(0.0f, std::floor(narrowed(c.scissor.x0))));
            state.scissor[2] = static_cast<uint16_t>(std::max(0.0f, std::ceil(narrowed(c.scissor.x1 + 1.0f)) - 1.0f));
        }
        const size_t firstVertex = m_vertices.size();

        const uint32_t test = static_cast<uint32_t>(c.test);
        state.alphaMode = 1;
        if ((test & 1u) != 0u)
        {
            state.alphaMode = static_cast<uint8_t>((test >> 1) & 7u);
            if (state.alphaMode != 1u)
            {
                state.alphaRef = static_cast<uint8_t>((test >> 4) & 0xFFu);
                state.alphaFail = static_cast<uint8_t>((test >> 12) & 3u);
            }
        }
        if ((test & 0x4000u) != 0u)
            warn("destination alpha test");
        const bool depthOn = (test & 0x10000u) != 0u;
        state.depthTest = depthOn ? static_cast<uint8_t>((test >> 17) & 3u) : 1u;
        state.depthWrite = c.zbuf.zmask || !depthOn ? 0u : 1u;
        if (state.depthTest == 0u)
            return;
        state.zbp = state.depthTest == 1u && !state.depthWrite ? kNoDepth : c.zbuf.zbp;

        if (s.prim.abe)
        {
            state.blend = 1;
            state.alpha = static_cast<uint32_t>(c.alpha & 0xFFu);
            state.fix = ((state.alpha >> 4) & 3u) >= 2u ? static_cast<uint32_t>((c.alpha >> 32) & 0xFFu) : 0u;
            state.pabe = s.pabe ? 1 : 0;
        }
        state.fba = (c.fba & 1u) != 0u ? 1 : 0;
        if (s.prim.fge)
        {
            state.fog = 1;
            state.fogColor[0] = s.fogR;
            state.fogColor[1] = s.fogG;
            state.fogColor[2] = s.fogB;
        }
        const float texW = static_cast<float>(std::max<uint32_t>(s.textureWidth, 1u)), texH = static_cast<float>(std::max<uint32_t>(s.textureHeight, 1u));
        if (s.prim.tme)
        {
            state.textured = 1;
            state.tfx = c.tex0.tfx;
            state.tcc = c.tex0.tcc;
            const int filter = m_filter.load(std::memory_order_relaxed);
            state.linear = filter == 1 ? 1 : filter == 2 ? 0 : s.linearFilter ? 1 : 0;
            state.texW = texW;
            state.texH = texH;
            state.wrap[0] = static_cast<uint8_t>(c.clamp & 3u);
            state.wrap[1] = static_cast<uint8_t>((c.clamp >> 2) & 3u);
            if (state.wrap[0] >= 2u)
            {
                state.regionMin[0] = static_cast<float>((c.clamp >> 4) & 0x3FFu);
                state.regionMax[0] = static_cast<float>((c.clamp >> 14) & 0x3FFu);
            }
            if (state.wrap[1] >= 2u)
            {
                state.regionMin[1] = static_cast<float>((c.clamp >> 24) & 0x3FFu);
                state.regionMax[1] = static_cast<float>((c.clamp >> 34) & 0x3FFu);
            }
            if (m_lastTexture != 0u && m_lastWrites == m_writes && m_lastPalette == paletteKey && std::memcmp(&m_lastTex0, &c.tex0, sizeof(GSTex0Reg)) == 0 &&
                palette)
                state.texture = m_lastTexture;
            else
            {
                state.texture = texture(s, palette, paletteKey);
                m_lastTex0 = c.tex0;
                m_lastPalette = paletteKey;
                m_lastWrites = m_writes;
                m_lastTexture = palette ? state.texture : 0u;
            }
        }

        if (m_runs.empty() || std::memcmp(&m_runs.back().state, &state, sizeof(State)) != 0)
        {
            // The pages this draws on now belong to the card.
            const uint32_t pageHeight = sixteen ? 64u : 32u;
            const uint32_t count = std::min(kPages, state.fbw * ((c.scissor.y1 + pageHeight) / pageHeight));
            // A target seen for the first time must exist before its pages count as drawn (it loads what is there).
            Target &t = target(state.fbp, state.fbw, state.fpsm, c.scissor.y1 + 1u);
            if (t.stale)
            {
                flush();
                loadTarget(t);
            }
            for (uint32_t i = 0; i < count; ++i)
                m_drawnPages[(state.fbp + i) % kPages] = true;
            m_runs.push_back({state, static_cast<uint32_t>(m_vertices.size()), 0u});
        }

        const float ofx = static_cast<float>(c.xyoffset.ofx >> 4), ofy = static_cast<float>(c.xyoffset.ofy >> 4);
        const GSVertex &last = batch.vertices[needed - 1u];
        const auto make = [&](const GSVertex &v, const GSVertex &color)
        {
            Vertex out{};
            out.x = v.x - ofx;
            out.y = v.y - ofy;
            out.z = static_cast<float>(std::min(v.z / kDepthRange, 1.0));
            out.rgba[0] = color.r;
            out.rgba[1] = color.g;
            out.rgba[2] = color.b;
            out.rgba[3] = color.a;
            if (s.prim.fst)
            {
                out.s = static_cast<float>(v.u) / 16.0f / texW;
                out.t = static_cast<float>(v.v) / 16.0f / texH;
                out.q = 1.0f;
            }
            else
            {
                out.s = v.s;
                out.t = v.t;
                out.q = v.q;
            }
            out.fog = static_cast<float>(v.fog);
            return out;
        };

        if (needed == 3u)
        {
            for (int i = 0; i < 3; ++i)
                m_vertices.push_back(make(batch.vertices[static_cast<size_t>(i)], s.prim.iip ? batch.vertices[static_cast<size_t>(i)] : last));
        }
        else if (type == GS_PRIM_SPRITE)
        {
            Vertex a = make(batch.vertices[0], last), b = make(last, last);
            a.z = b.z;
            a.fog = b.fog;
            // Texel positions per corner, divided out: a sprite has no perspective.
            for (Vertex *v : {&a, &b})
            {
                const float q = std::fabs(v->q) < 1e-30f ? 1.0f : std::fabs(v->q);
                v->s /= q;
                v->t /= q;
                v->q = 1.0f;
            }
            if (s.prim.tme)
            {
                // Games aim at texel centres (0.5 to 255.5) or edges (0 to 256): filtering stays inside either way.
                const float u0 = std::min(a.s, b.s) * texW, u1 = std::max(a.s, b.s) * texW, v0 = std::min(a.t, b.t) * texH, v1 = std::max(a.t, b.t) * texH;
                float bounds[4] = {std::floor(u0) + 0.5f, std::floor(v0) + 0.5f, std::ceil(u1) - 0.5f + 1e-4f, std::ceil(v1) - 0.5f + 1e-4f};
                // An end one texel past the texture was never reached at the console's size.
                if (m_scale > 1 && u1 <= texW + 1.0f && u0 < texW - 1.0f)
                    bounds[2] = std::min(bounds[2], texW - 0.5f);
                if (m_scale > 1 && v1 <= texH + 1.0f && v0 < texH - 1.0f)
                    bounds[3] = std::min(bounds[3], texH - 0.5f);
                if (bounds[2] > bounds[0] && bounds[3] > bounds[1])
                {
                    std::memcpy(a.bounds, bounds, sizeof(bounds));
                    std::memcpy(b.bounds, bounds, sizeof(bounds));
                }
            }
            if (a.x > b.x)
            {
                std::swap(a.x, b.x);
                std::swap(a.s, b.s);
            }
            if (a.y > b.y)
            {
                std::swap(a.y, b.y);
                std::swap(a.t, b.t);
            }
            // The GS covers the pixels from ceil(first) to before the second corner, and takes the texel of each at its
            // corner. Larger, a sprite keeps its fraction of a pixel, unless it is the sixteenth games shave off an edge.
            // Across a 512-wide picture, 2D is laid out for 640 and cut to sixteenths, piece by piece: back on that grid,
            // neighbouring pieces meet without a gap.
            const auto axis = [&](float &p0, float &p1, float &c0, float &c1, bool squeezed)
            {
                const auto snap = [&](float p)
                {
                    if (m_scale == 1)
                        return std::ceil(p);
                    const float whole = std::round(p);
                    if (std::fabs(p - whole) < 0.07f && !squeezed)
                        return whole;
                    const float laid = std::round(p * 1.25f);
                    return squeezed && std::fabs(p * 1.25f - laid) < 0.2f ? laid * 0.8f : p;
                };
                const float step = p1 - p0 > 0.0f ? (c1 - c0) / (p1 - p0) : 0.0f, shift = m_scale == 1 ? 0.5f : 0.0f;
                const float e0 = snap(p0), e1 = snap(p1), from = p0, base = c0;
                c0 = base + (e0 - shift - from) * step;
                c1 = base + (e1 - shift - from) * step;
                p0 = e0;
                p1 = e1;
            };
            axis(a.x, b.x, a.s, b.s, state.fbw == 8u);
            axis(a.y, b.y, a.t, b.t, false);
            Vertex right = a, below = a;
            right.x = b.x;
            right.s = b.s;
            below.y = b.y;
            below.t = b.t;
            for (const Vertex &v : {a, right, below, right, b, below})
                m_vertices.push_back(v);
        }
        else
        {
            // Lines and points: as wide as one of the console's pixels.
            Vertex a = make(batch.vertices[0], s.prim.iip || needed == 1u ? batch.vertices[0] : last), b = needed == 1u ? a : make(last, last);
            float dx = b.x - a.x, dy = b.y - a.y;
            if (needed == 1u)
            {
                a.x = std::trunc(a.x);
                a.y = std::trunc(a.y) + 0.5f;
                b = a;
                b.x += 1.0f;
                dx = 1.0f;
                dy = 0.0f;
            }
            else
                for (Vertex *v : {&a, &b})
                {
                    v->x += 0.5f;
                    v->y += 0.5f;
                }
            const bool steep = std::fabs(dy) > std::fabs(dx);
            Vertex a2 = a, b2 = b;
            const float half = 0.5f;
            (steep ? a.x : a.y) -= half;
            (steep ? a2.x : a2.y) += half;
            (steep ? b.x : b.y) -= half;
            (steep ? b2.x : b2.y) += half;
            for (const Vertex &v : {a, b, a2, b, b2, a2})
                m_vertices.push_back(v);
        }
        if (wide && !fromVu && !(s.prim.tme && wasDrawn(c.tex0.tbp0)))
        {
            float left = kWidth, right = 0.0f;
            for (size_t i = firstVertex; i < m_vertices.size(); ++i)
            {
                left = std::min(left, m_vertices[i].x);
                right = std::max(right, m_vertices[i].x);
            }
            const bool movie = s.prim.tme && c.tex0.tbw == 8u && (c.tex0.psm == GS_PSM_CT32 || c.tex0.psm == GS_PSM_CT24);
            if (left > 1.0f || right < kWidth - 1.0f || movie)
                for (size_t i = firstVertex; i < m_vertices.size(); ++i)
                    m_vertices[i].x = narrowed(m_vertices[i].x);
        }
        m_runs.back().count = static_cast<uint32_t>(m_vertices.size()) - m_runs.back().first;
    }

    void GlRenderer::flush()
    {
        if (m_runs.empty())
            return;
        m_statRuns += m_runs.size();
        m_statVertices += m_vertices.size();
        ps2_gl::BindVertexArray(m_vertexArray);
        ps2_gl::BindBuffer(GL_ARRAY_BUFFER, m_vertexBuffer);
        ps2_gl::BufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(m_vertices.size() * sizeof(Vertex)), m_vertices.data(), GL_STREAM_DRAW);
        ps2_gl::UseProgram(m_program);
        ps2_gl::ActiveTexture(GL_TEXTURE0);
        ps2_gl::Uniform1i(m_uniforms["image"], 0);
        ps2_gl::Enable(GL_SCISSOR_TEST);
        const GLint uSize = m_uniforms["targetSize"], uTexture = m_uniforms["textureSize_"], uRegion = m_uniforms["region"], uWrap = m_uniforms["wrap"],
                    uLinear = m_uniforms["linear"], uTextured = m_uniforms["textured"], uFunction = m_uniforms["function"], uAlpha = m_uniforms["textureAlpha"],
                    uFogged = m_uniforms["fogged"], uFogColor = m_uniforms["fogColor"], uTest = m_uniforms["alphaTest"], uSource = m_uniforms["source"],
                    uPerPixel = m_uniforms["perPixelBlend"], uForce = m_uniforms["forceAlpha"];
        for (const Run &run : m_runs)
        {
            const State &s = run.state;
            if (run.count == 0u)
                continue;
            Target &t = target(s.fbp, s.fbw, s.fpsm, s.scissor[3] + 1u);
            GLuint depthTexture = 0;
            if (s.zbp != kNoDepth)
                depthTexture = depth(s.zbp, t.width, t.height).texture;
            ps2_gl::BindFramebuffer(GL_FRAMEBUFFER, t.framebuffer);
            if (depthTexture && t.attachedDepth != depthTexture)
            {
                ps2_gl::FramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, depthTexture, 0);
                t.attachedDepth = depthTexture;
            }
            ps2_gl::Viewport(0, 0, static_cast<GLsizei>(t.width) * m_scale, static_cast<GLsizei>(t.height) * m_scale);
            ps2_gl::Uniform2f(uSize, static_cast<float>(t.width), static_cast<float>(t.height));
            ps2_gl::Scissor(s.scissor[0] * m_scale, s.scissor[1] * m_scale, (std::max(s.scissor[2] + 1, static_cast<int>(s.scissor[0])) - s.scissor[0]) * m_scale,
                      (std::max(s.scissor[3] + 1, static_cast<int>(s.scissor[1])) - s.scissor[1]) * m_scale);
            if (s.zbp != kNoDepth)
            {
                ps2_gl::Enable(GL_DEPTH_TEST);
                ps2_gl::DepthFunc(s.depthTest == 1u ? GL_ALWAYS : s.depthTest == 2u ? GL_GEQUAL : GL_GREATER);
            }
            else
                ps2_gl::Disable(GL_DEPTH_TEST);

            // result = (A - B) * C + D over Cs, Cd and 0: a multiplier for each of Cs and Cd.
            float source[4] = {1.0f, 0.0f, 0.0f, -1.0f};
            if (s.blend)
            {
                const uint32_t a = s.alpha & 3u, b = (s.alpha >> 2) & 3u, factor = (s.alpha >> 4) & 3u, d = (s.alpha >> 6) & 3u;
                const int sourceFactor = (a == 0u) - (b == 0u), sourceOne = d == 0u, destFactor = (a == 1u) - (b == 1u), destOne = d == 1u;
                GLenum equation = GL_FUNC_ADD, dest = GL_ZERO;
                source[0] = static_cast<float>(sourceOne);
                source[1] = static_cast<float>(sourceFactor);
                source[2] = sourceFactor == 1 && destFactor == -1 ? 1.0f : 0.0f;
                if (factor >= 2u)
                    source[3] = static_cast<float>(s.fix);
                else if (factor == 1u)
                {
                    warn("blending by the destination's alpha");
                    source[3] = 128.0f;
                }
                if (sourceFactor == -1 && !sourceOne)
                {
                    source[1] = 1.0f;
                    equation = GL_FUNC_REVERSE_SUBTRACT;
                }
                if (destFactor == 0)
                    dest = destOne ? GL_ONE : GL_ZERO;
                else if (destFactor == 1)
                {
                    dest = destOne ? GL_ONE : GL_SRC1_ALPHA;
                    if (destOne)
                        warn("a destination made brighter");
                }
                else if (destOne)
                    dest = GL_ONE_MINUS_SRC1_ALPHA;
                else
                {
                    dest = GL_SRC1_ALPHA;
                    equation = GL_FUNC_SUBTRACT;
                }
                ps2_gl::Enable(GL_BLEND);
                ps2_gl::BlendEquationSeparate(equation, GL_FUNC_ADD);
                ps2_gl::BlendFuncSeparate(GL_ONE, dest, GL_ONE, GL_ZERO);
            }
            else
                ps2_gl::Disable(GL_BLEND);
            ps2_gl::Uniform4fv(uSource, 1, source);
            ps2_gl::Uniform1i(uPerPixel, s.pabe);
            ps2_gl::Uniform1i(uForce, s.fba);
            ps2_gl::Uniform1i(uFogged, s.fog);
            ps2_gl::Uniform3f(uFogColor, s.fogColor[0], s.fogColor[1], s.fogColor[2]);
            ps2_gl::Uniform1i(uTextured, s.textured && s.texture ? 1 : 0);
            if (s.textured && s.texture)
            {
                ps2_gl::BindTexture(GL_TEXTURE_2D, s.texture);
                ps2_gl::BindSampler(0, m_samplers[s.linear][s.wrap[0] == 1u][s.wrap[1] == 1u]);
                ps2_gl::Uniform2f(uTexture, s.texW, s.texH);
                ps2_gl::Uniform4f(uRegion, s.regionMin[0], s.regionMin[1], s.regionMax[0], s.regionMax[1]);
                ps2_gl::Uniform2i(uWrap, s.wrap[0], s.wrap[1]);
                ps2_gl::Uniform1i(uLinear, s.linear);
                ps2_gl::Uniform1i(uFunction, s.tfx);
                ps2_gl::Uniform1i(uAlpha, s.tcc);
            }
            const auto draw = [&](int keepsFailing, bool color, bool alpha, bool depthWrite)
            {
                if (!color && !alpha && !depthWrite)
                    return;
                ps2_gl::Uniform3i(uTest, s.alphaMode, s.alphaRef, keepsFailing);
                ps2_gl::ColorMask(color && (s.colorMask & 1u), color && (s.colorMask & 2u), color && (s.colorMask & 4u), alpha && (s.colorMask & 8u));
                ps2_gl::DepthMask(depthWrite ? GL_TRUE : GL_FALSE);
                ps2_gl::DrawArrays(GL_TRIANGLES, static_cast<GLint>(run.first), static_cast<GLsizei>(run.count));
            };
            draw(0, true, true, s.depthWrite != 0u);
            if (s.alphaFail != 0u) // what fails the alpha test still writes something
                draw(1, s.alphaFail != 2u, s.alphaFail == 1u, s.alphaFail == 2u && s.depthWrite != 0u);
        }
        ps2_gl::BindSampler(0, 0);
        ps2_gl::ColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        ps2_gl::DepthMask(GL_TRUE);
        ps2_gl::Disable(GL_SCISSOR_TEST);
        ps2_gl::Disable(GL_BLEND);
        ps2_gl::Disable(GL_DEPTH_TEST);
        m_runs.clear();
        m_vertices.clear();
        if (const GLenum error = ps2_gl::GetError(); error != GL_NO_ERROR)
            warn(("OpenGL error " + std::to_string(error)).c_str());
    }

    void GlRenderer::Clear(const GSContext &c, uint32_t rgba)
    {
        if (!m_ready)
            setUp();
        flush();
        Target &t = target(c.frame.fbp, std::max(c.frame.fbw, 1u), c.frame.psm, c.scissor.y1 + 1u);
        ps2_gl::BindFramebuffer(GL_FRAMEBUFFER, t.framebuffer);
        ps2_gl::Disable(GL_SCISSOR_TEST);
        ps2_gl::ClearColor(static_cast<float>(rgba & 0xFFu) / 255.0f, static_cast<float>((rgba >> 8) & 0xFFu) / 255.0f, static_cast<float>((rgba >> 16) & 0xFFu) / 255.0f,
                     static_cast<float>(rgba >> 24) / 255.0f);
        ps2_gl::Clear(GL_COLOR_BUFFER_BIT);
        t.stale = false;
        uint32_t first = 0, count = 0;
        pagesOf(t, first, count);
        for (uint32_t i = 0; i < count; ++i)
            m_drawnPages[(first + i) % kPages] = true;
    }

    void GlRenderer::Present(const GSPresentationRequest &display)
    {
        if (!m_ready)
            setUp();
        flush();
        ++m_frame;
        // Textures not drawn for two seconds go.
        if (m_frame % 60u == 0u)
        {
            std::erase_if(m_slots, [&](const auto &slot) { return slot.second.frame + 120u < m_frame; });
            for (auto it = m_images.begin(); it != m_images.end();)
            {
                if (it->second.frame + 120u < m_frame)
                {
                    ps2_gl::DeleteTextures(1, &it->second.texture);
                    it = m_images.erase(it);
                }
                else
                    ++it;
            }
            m_lastTexture = 0;
        }
        if (static const bool stats = std::getenv("PS2X_GS_STATS") != nullptr; stats && m_frame % 300u == 0u)
        {
            std::fprintf(stderr, "[gsgl] per frame: runs %llu vertices %llu hashed %.1f decoded %.1f stored %.2f loaded %.2f ; images %zu\n",
                         static_cast<unsigned long long>(m_statRuns / 300u), static_cast<unsigned long long>(m_statVertices / 300u), static_cast<double>(m_statHashed) / 300.0,
                         static_cast<double>(m_statDecoded) / 300.0, static_cast<double>(m_statStores) / 300.0, static_cast<double>(m_statLoads) / 300.0, m_images.size());
            m_statRuns = m_statVertices = m_statDecoded = m_statHashed = m_statStores = m_statLoads = 0;
        }

        const bool first = (display.pmode & 1u) != 0u;
        const uint64_t dispfb = first ? display.dispfb1 : display.dispfb2, size = first ? display.display1 : display.display2;
        if ((display.pmode & 3u) != 0u && size != 0u)
        {
            const uint32_t fbp = static_cast<uint32_t>(dispfb & 0x1FFu), fbw = static_cast<uint32_t>((dispfb >> 9) & 0x3Fu), psm = static_cast<uint32_t>((dispfb >> 15) & 0x1Fu);
            const uint32_t x = static_cast<uint32_t>((dispfb >> 32) & 0x7FFu), y = static_cast<uint32_t>((dispfb >> 43) & 0x7FFu);
            uint32_t width = (static_cast<uint32_t>((size >> 32) & 0xFFFu) + 1u) / (static_cast<uint32_t>((size >> 23) & 0xFu) + 1u);
            uint32_t height = (static_cast<uint32_t>((size >> 44) & 0x7FFu) + 1u) / (static_cast<uint32_t>((size >> 27) & 3u) + 1u);
            if (fbw != 0u && width > 1u && height > 1u)
            {
                width = std::min(width, fbw * 64u - std::min(x, fbw * 64u - 1u));
                height = std::min(height, 512u);
                Target &t = target(fbp, fbw, psm, y + height);
                if (t.stale)
                    loadTarget(t);
                const uint32_t w = width * static_cast<uint32_t>(m_scale), h = height * static_cast<uint32_t>(m_scale);
                int index = 0;
                {
                    std::lock_guard<std::mutex> lock(m_frontMutex);
                    while (index == m_newest || index == m_shown)
                        ++index;
                }
                Front &front = m_fronts[static_cast<size_t>(index)];
                // Never more than a few pictures ahead of the card.
                if (front.fence)
                    ps2_gl::ClientWaitSync(front.fence, GL_SYNC_FLUSH_COMMANDS_BIT, 100000000ull);
                if (front.width != w || front.height != h)
                {
                    if (front.texture)
                        ps2_gl::DeleteTextures(1, &front.texture);
                    else
                        ps2_gl::GenFramebuffers(1, &front.framebuffer);
                    front.texture = makeTexture(GL_RGBA8, w, h, GL_RGBA, GL_UNSIGNED_BYTE);
                    front.width = w;
                    front.height = h;
                    ps2_gl::BindFramebuffer(GL_FRAMEBUFFER, front.framebuffer);
                    ps2_gl::FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, front.texture, 0);
                }
                ps2_gl::Disable(GL_SCISSOR_TEST);
                ps2_gl::BindFramebuffer(GL_READ_FRAMEBUFFER, t.framebuffer);
                ps2_gl::BindFramebuffer(GL_DRAW_FRAMEBUFFER, front.framebuffer);
                const GLint sx = static_cast<GLint>(x) * m_scale, sy = static_cast<GLint>(y) * m_scale;
                ps2_gl::BlitFramebuffer(sx, sy, sx + static_cast<GLint>(w), sy + static_cast<GLint>(h), 0, 0, static_cast<GLint>(w), static_cast<GLint>(h), GL_COLOR_BUFFER_BIT, GL_NEAREST);
                // The console's alpha means nothing to the window.
                ps2_gl::ColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_TRUE);
                ps2_gl::ClearColor(0.0f, 0.0f, 0.0f, 1.0f);
                ps2_gl::Clear(GL_COLOR_BUFFER_BIT);
                ps2_gl::ColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
                if (front.fence)
                    ps2_gl::DeleteSync(front.fence);
                front.fence = ps2_gl::FenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
                ps2_gl::Flush();
                std::lock_guard<std::mutex> lock(m_frontMutex);
                front.serial = ++m_serial;
                m_newest = index;
            }
        }

        m_narrow = m_wantedNarrow.load();
        if (const int wanted = m_wantedScale.load(); wanted != m_scale)
        {
            for (auto &[page, t] : m_targets)
            {
                storeTarget(t);
                ps2_gl::DeleteTextures(1, &t.texture);
                ps2_gl::DeleteFramebuffers(1, &t.framebuffer);
            }
            for (auto &[page, d] : m_depths)
                ps2_gl::DeleteTextures(1, &d.texture);
            m_targets.clear();
            m_depths.clear();
            m_scale = wanted;
        }
    }

    GSGpuRenderer::Picture GlRenderer::Acquire()
    {
        std::lock_guard<std::mutex> lock(m_frontMutex);
        if (m_newest < 0)
            return {};
        m_shown = m_newest;
        Front &front = m_fronts[static_cast<size_t>(m_shown)];
        if (front.fence)
            ps2_gl::WaitSync(front.fence, 0, GL_TIMEOUT_IGNORED);
        return {front.texture, front.width, front.height, front.serial};
    }
}

std::unique_ptr<GSGpuRenderer> MakeGSGlRenderer(int scale, const std::function<void *(const char *)> &find, std::function<void()> attach)
{
    if (!ps2_gl::load(find))
        return nullptr;
    return std::make_unique<GlRenderer>(scale, std::move(attach));
}
