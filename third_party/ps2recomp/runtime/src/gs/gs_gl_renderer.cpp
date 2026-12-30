#include "runtime/gs/gs_gpu_renderer.h"
#include "runtime/gs/ps2_gs_common.h"
#include "runtime/gs/ps2_gs_memory.h"

#include "gs_between_pace.h"
#include "gs_frame_blend.h"
#include "gs_gl_api.h"
#include "gs_pages.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bitset>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>

namespace
{
    constexpr uint32_t kPages = 512u;
    constexpr uint32_t kNoDepth = 0xFFFFFFFFu;
    // Depth is kept as a float over this range: every 24-bit value is exact, and what is nearer (2D is drawn at the
    // very front, 0xFFFFFFFF) is the front.
    constexpr double kDepthRange = 16777216.0;

    using ps2_blend::Vertex;

    // All that decides how a run of triangles is drawn. Compared as bytes: always zeroed first.
    struct State
    {
        uint32_t fbp, fbw, fpsm, zbp;
        uint32_t texture;
        float texW, texH;
        float regionMin[2], regionMax[2];
        float part[4]; // what of the texture the image is, in texels: x, y, width and height; no width for the game's own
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

    struct Program
    {
        GLuint id = 0;
        GLint size = -1, texture = -1, region = -1, wrap = -1, linear = -1, textured = -1, function = -1, alpha = -1, fogged = -1, fogColor = -1, test = -1,
              source = -1, perPixel = -1, force = -1, image = -1, at = -1, factorInAlpha = -1, part = -1;
    };

    // What was drawn into a picture since it was last shown, kept to draw it again between two of the game's.
    struct Record
    {
        ps2_blend::Frame frame;
        std::vector<Run> runs;
        bool whole = false;  // it starts from nothing: something covered all of it
        bool loaded = false; // some of it came from local memory: it cannot be drawn again
        uint32_t packet = ~0u;
        uint32_t idle = 0; // pictures shown since it was drawn into
    };

    struct BlendVertex
    {
        Vertex now;
        ps2_blend::Before before;
    };

    // One of the game's pictures, ready to be drawn at any point between the one before it and itself.
    struct Step
    {
        uint64_t tick = 0; // the vblank it was shown at
        double pushed = 0.0; // when the game had drawn it
        bool drawable = false, blend = false;
        std::vector<Run> runs;
        std::vector<BlendVertex> vertices; // until the window's thread puts them in the buffer
        GLuint buffer = 0;
        GLsync fence = nullptr; // the console's side is done with its textures
        uint32_t targetWidth = 0, targetHeight = 0;
        uint32_t x = 0, y = 0, width = 0, height = 0; // of the target, what is shown
        int scale = 1;
    };

    struct Target
    {
        uint32_t fbp = 0, fbw = 0, psm = 0;
        uint32_t width = 0, height = 0; // in the console's pixels
        GLuint texture = 0, framebuffer = 0;
        uint32_t attachedDepth = 0;
        // Local memory holds something newer for all of it: loaded before it is next drawn or shown.
        bool stale = true;
        bool touched = true; // and some of that is where the picture is shown
    };

    struct Depth
    {
        uint32_t width = 0, height = 0;
        GLuint texture = 0;
        bool fresh = false; // never cleared
    };

    struct TextureKey
    {
        uint32_t tbp, tbw, psm, width, height, texa;
        uint64_t palette;
        uint64_t part; // with a texture pack: CLAMP when it chooses a part, and the mip levels
        bool operator==(const TextureKey &) const = default;
    };
    struct TextureKeyHash
    {
        size_t operator()(const TextureKey &key) const
        {
            uint64_t h = key.palette ^ (key.part * 0xC2B2AE3D27D4EB4Full) ^ 0x9E3779B97F4A7C15ull;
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
        GSTexturePack::Found pack; // the image that takes its place, and that one once it has loaded
        GLuint packTexture = 0;
    };
    struct UsedTexture
    {
        GLuint texture = 0;
        float part[4]{}; // State::part
        bool waiting = false; // for the pack's image
    };

    const char *kVertexShader = R"(layout(location = 0) in vec3 position;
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

    // `at`: how far from the picture before (0) to this one (1).
    const char *kBlendVertexShader = R"(layout(location = 0) in vec3 position;
layout(location = 1) in vec4 color;
layout(location = 2) in vec3 stq;
layout(location = 3) in float fog;
layout(location = 4) in vec4 bounds;
layout(location = 5) in vec4 positionBefore; // and Q
layout(location = 6) in vec4 colorBefore;
layout(location = 7) in vec2 fogBefore;      // and how: 0 still, 1 straight, 2 in space
uniform vec2 targetSize;
uniform float at;
out vec4 vColor;
out vec3 vStq;
out float vFog;
flat out vec4 vBounds;
void main()
{
    vec3 p = position;
    vStq = stq;
    if (fogBefore.y > 1.5)
    {
        float w0 = 1.0 / positionBefore.w, w1 = 1.0 / stq.z, w = mix(w0, w1, at);
        p = mix(positionBefore.xyz * w0, position * w1, at) / w;
        vStq = vec3(stq.xy * w1, 1.0) / w;
    }
    else if (fogBefore.y > 0.5)
        p = mix(positionBefore.xyz, position, at);
    vColor = mix(colorBefore, color, at);
    vFog = mix(fogBefore.x, fog, at);
    vBounds = bounds;
    gl_Position = vec4(p.xy * 2.0 / targetSize - 1.0, p.z * 2.0 - 1.0, 1.0);
}
)";

    const char *kFragmentShader = R"(in vec4 vColor;
in vec3 vStq;
in float vFog;
flat in vec4 vBounds;
#ifdef ONE_OUTPUT
layout(location = 0) out vec4 outColor;
uniform int factorInAlpha; // 1: the alpha written is what the destination is multiplied by
#else
layout(location = 0, index = 0) out vec4 outColor;
layout(location = 0, index = 1) out vec4 outFactor;
#endif
uniform sampler2D image;
uniform vec2 textureSize_;
uniform vec4 region;      // clamped region: min u, min v, max u, max v (texels)
uniform ivec2 wrap;       // 0 repeat, 1 clamp, 2 region clamp, 3 region repeat
uniform vec4 part;        // of the texture, what the image is when it is a texture pack's: x, y, width and height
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

// A texture pack's image, finer than the texture: the pixel at that place of it.
vec4 packTexel(vec2 uv, vec2 across, vec2 down)
{
    vec2 inside = mod(floor(uv), textureSize_) + fract(uv) - part.xy;
    if (part.zw == textureSize_ && wrap.x < 2 && wrap.y < 2) inside = uv - part.xy;
    return textureGrad(image, inside / part.zw, across / part.zw, down / part.zw);
}

vec4 samplePack(vec2 uv, vec2 across, vec2 down)
{
    vec2 whole = floor(uv), rest = uv - whole;
    if (wrap.x == 3) uv.x = regionRepeat(whole.x, region.x, region.z) + rest.x;
    else if (wrap.x == 2) uv.x = clamp(uv.x, region.x, region.z + 0.999);
    else if (wrap.x == 1) uv.x = clamp(uv.x, 0.0, textureSize_.x - 0.001);
    if (wrap.y == 3) uv.y = regionRepeat(whole.y, region.y, region.w) + rest.y;
    else if (wrap.y == 2) uv.y = clamp(uv.y, region.y, region.w + 0.999);
    else if (wrap.y == 1) uv.y = clamp(uv.y, 0.0, textureSize_.y - 0.001);
    return packTexel(uv, across, down);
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
    if (part.z > 0.0)
    {
        vec2 across = dFdx(uv), down = dFdy(uv);
        if (vBounds.z > vBounds.x) uv = clamp(uv, vBounds.xy - 0.499, vBounds.zw + 0.499);
        return samplePack(uv, across, down);
    }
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
#ifdef ONE_OUTPUT
    if (factorInAlpha != 0) outColor.a = min(k, 1.0);
#else
    outFactor = vec4(min(k, 1.0));
#endif
}
)";

    // What the shaders above begin with on this context. Blending takes a colour and a factor from the shader at once
    // (two outputs), which OpenGL ES has as an extension: without it, a draw that needs both is made twice (drawRuns).
    std::string shaderStart(bool twoOutputs)
    {
#if defined(MHF_GLES)
        return std::string("#version 300 es\n") + (twoOutputs ? "#extension GL_EXT_blend_func_extended : require\n" : "#define ONE_OUTPUT\n") +
               "precision highp float;\nprecision highp int;\nprecision highp sampler2D;\n";
#else
        return std::string("#version 330 core\n") + (twoOutputs ? "" : "#define ONE_OUTPUT\n");
#endif
    }

    GLuint compile(GLenum type, const std::string &text)
    {
        const GLuint shader = ps2_gl::CreateShader(type);
        const char *source = text.c_str();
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

    using ps2_pages::Layout;
    using ps2_pages::layoutOf;

    using ReadFn = uint32_t (*)(uint8_t *, uint32_t, uint32_t, uint32_t, uint32_t);

    class GlRenderer final : public GSGpuRenderer
    {
    public:
        ~GlRenderer() override
        {
            {
                std::lock_guard<std::mutex> lock(m_jobMutex);
                m_leaving = true;
            }
            m_jobChange.notify_all();
            if (m_matching.joinable())
                m_matching.join();
        }
        GlRenderer(int scale, std::function<void()> attach) : m_scale(std::clamp(scale, 1, 10)), m_detail(m_scale), m_wantedScale(m_scale), m_attach(std::move(attach)) {}

        void Initialize(uint8_t *vram, uint32_t vramSize) override
        {
            m_vram = vram;
            m_vramSize = vramSize;
            MemoryWritten(0, kPages);
        }

        void Draw(const GSPrimitiveBatch &batch, const uint32_t *palette, uint64_t paletteKey) override;
        void Clear(const GSContext &context, uint32_t rgba) override;
        void Place(float x, float y) override;
        void MemoryWritten(uint32_t firstPage, uint32_t pageCount) override;
        void MemoryWanted(uint32_t firstPage, uint32_t pageCount) override;
        void Present(const GSPresentationRequest &display) override;
        void SetScale(int scale) override { m_wantedScale.store(std::clamp(scale, 1, 10)); }
        void SetTextureFilter(int filter) override { m_filter.store(filter, std::memory_order_relaxed); }
        void SetTexturePack(std::unique_ptr<GSTexturePack> pack) override { m_pack = std::move(pack); }
        void SetFrameRate(int fps) override { m_wantedRate.store(std::clamp(fps, 30, 240)); }
        void SetWindow(int height, float refresh) override
        {
            m_windowHeight.store(height);
            m_refresh.store(refresh);
        }
        void SetWide(float stretch) override { m_wantedNarrow.store(1.0f / std::clamp(stretch, 1.0f, 3.0f)); }
        Picture Acquire() override;

    private:
        struct Job;
        void setUp();
        Target &target(uint32_t fbp, uint32_t fbw, uint32_t psm, uint32_t height);
        Depth &depth(uint32_t zbp, uint32_t width, uint32_t height);
        void loadTarget(Target &target);
        void storeTarget(Target &target);
        void flush();
        Program makeProgram(const char *vertexShader);
        void vertexLayout(GLsizei stride);
        template <typename Bind>
        void drawRuns(const std::vector<Run> &runs, const Program &program, int scale, bool alphaMatters, Bind &&bind);
        void record(const Run &run, const GSDrawState &state, size_t firstVertex, bool solid);
        void pushStep(const GSPresentationRequest &display, const Target &target, uint32_t x, uint32_t y, uint32_t width, uint32_t height);
        void matchSteps();
        void finishStep(Job &job);
        void uploadStep(Step &step);
        void drawStep(const Step &step, float at, int scale);
        void takeTimes();
        void retire(std::shared_ptr<Step> step);
        double shownTick(double when) const;
        Picture newestFront();
        bool wasDrawn(uint32_t tbp) const;
        // Whether the IPU made anything in the last second.
        bool moviePlays()
        {
            if (const uint32_t made = ps2IpuPictures(); made != m_moviePictures)
            {
                m_moviePictures = made;
                m_movieFrame = m_frame;
            }
            return m_moviePictures != 0u && m_frame - m_movieFrame < 60u;
        }
        UsedTexture texture(const GSDrawState &state, const uint32_t *palette, uint64_t paletteKey);
        UsedTexture used(TextureImage &image);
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
        // With no framebuffer bound: some OpenGL ES drivers take a deleted texture's place off the one that is, whatever it has.
        void deleteTexture(GLuint texture) const
        {
            ps2_gl::BindFramebuffer(GL_FRAMEBUFFER, 0);
            ps2_gl::DeleteTextures(1, &texture);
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
        int m_scale;  // of the targets the console draws into
        int m_detail; // of what the player sees: the same, unless the window's thread draws it again
        std::atomic<int> m_wantedScale;
        std::atomic<int> m_filter{0};
        float m_narrow = 1.0f; // what the width of 2D is multiplied by
        uint32_t m_moviePictures = 0; // moviePlays()
        uint64_t m_movieFrame = 0;
        std::atomic<float> m_wantedNarrow{1.0f};
        std::function<void()> m_attach;
        bool m_ready = false;
        bool m_twoOutputs = true; // the shaders give the blending a factor next to the colour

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
        uint64_t m_lastClamp = 0;
        UsedTexture m_lastTexture;
        std::unique_ptr<GSTexturePack> m_pack;

        Program m_program;
        GLuint m_vertexArray = 0, m_vertexBuffer = 0, m_samplers[2][2][2]{}, m_packSamplers[2][2]{};
        GLuint m_loadTexture = 0, m_loadFramebuffer = 0, m_storeTexture = 0, m_storeFramebuffer = 0;
        uint32_t m_storeWidth = 0, m_storeHeight = 0;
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

        // Pictures in between (SetFrameRate above the game's own). The console's thread keeps what each picture was drawn
        // with, a thread of its own finds it in the next, which would take the game up to half of its time, and the window's
        // thread draws the moment it is about to show.
        std::atomic<int> m_wantedRate{30};
        std::map<uint32_t, Record> m_records; // by frame base page
        std::vector<ps2_blend::Place> m_places; // of the picture being drawn, until something is drawn into it
        uint32_t m_lastShown = ~0u;
        uint32_t m_shownRows = 512; // of a target, from its top: what is shown, and more is not seen

        struct Job
        {
            std::shared_ptr<Step> step;
            ps2_blend::Frame frame;
        };
        std::thread m_matching;
        std::mutex m_jobMutex;
        std::condition_variable m_jobChange;
        std::deque<Job> m_jobs;
        std::vector<ps2_blend::Frame> m_freeFrames;
        bool m_working = false, m_leaving = false;
        // The matching thread's; the console's while there is nothing to match.
        ps2_blend::Frame m_before; // the last picture's
        bool m_hasBefore = false;
        ps2_blend::Matcher m_matcher;
        std::vector<ps2_blend::Before> m_beforeVertices;

        std::mutex m_stepMutex;
        std::deque<std::shared_ptr<Step>> m_steps;
        std::vector<GLuint> m_freeBuffers;
        std::vector<std::vector<BlendVertex>> m_freeVertices;
        std::vector<GLsync> m_oldFences; // for the console's thread to delete: the matching one has no OpenGL
        struct Arrival
        {
            uint64_t tick;
            double when;
        };
        std::deque<Arrival> m_arrivals; // of the last pictures
        double m_period = 0.016667, m_shownFrom = 0.0, m_shownSince = 0.0;

        // The window's thread's.
        Program m_blendProgram;
        GLuint m_blendVertexArray = 0, m_blendTexture = 0, m_blendDepth = 0, m_blendFramebuffer = 0;
        uint32_t m_blendWidth = 0, m_blendHeight = 0;
        std::shared_ptr<Step> m_drawnStep;
        float m_drawnAt = -1.0f;
        double m_due = 0.0;
        // How long the card takes for them.
        struct Timer
        {
            GLuint query = 0;
            bool running = false;
            ps2_blend::Pace::Choice drawn;
        };
        std::array<Timer, 6> m_timers{};
        size_t m_nextTimer = 0u;
        ps2_blend::Pace m_pace;
        std::atomic<int> m_windowHeight{0};
        std::atomic<float> m_refresh{0.0f};
        double m_statSince = 0.0;
        double m_statBehind = 0.0, m_statMatching = 0.0, m_statLateness = 0.0, m_statGap = 0.0; // the matching thread's
        uint32_t m_statSteps = 0u;
        uint32_t m_statMade = 0, m_statLate = 0;
        bool m_wasLate = false;
        uint64_t m_shownSerial = 0, m_shownFront = 0;
        Picture m_picture;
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

    Program GlRenderer::makeProgram(const char *vertexShader)
    {
        Program p;
        const std::string start = shaderStart(m_twoOutputs);
        const GLuint vertex = compile(GL_VERTEX_SHADER, start + vertexShader), fragment = compile(GL_FRAGMENT_SHADER, start + kFragmentShader);
        p.id = ps2_gl::CreateProgram();
        ps2_gl::AttachShader(p.id, vertex);
        ps2_gl::AttachShader(p.id, fragment);
        ps2_gl::LinkProgram(p.id);
        GLint ok = 0;
        ps2_gl::GetProgramiv(p.id, GL_LINK_STATUS, &ok);
        if (!ok)
        {
            char log[2048] = {};
            ps2_gl::GetProgramInfoLog(p.id, sizeof(log) - 1, nullptr, log);
            std::fprintf(stderr, "[gsgl] link: %s\n", log);
        }
        const auto find = [&](const char *name) { return ps2_gl::GetUniformLocation(p.id, name); };
        p.size = find("targetSize");
        p.texture = find("textureSize_");
        p.region = find("region");
        p.wrap = find("wrap");
        p.linear = find("linear");
        p.textured = find("textured");
        p.function = find("function");
        p.alpha = find("textureAlpha");
        p.fogged = find("fogged");
        p.fogColor = find("fogColor");
        p.test = find("alphaTest");
        p.source = find("source");
        p.perPixel = find("perPixelBlend");
        p.force = find("forceAlpha");
        p.image = find("image");
        p.at = find("at");
        p.factorInAlpha = find("factorInAlpha");
        p.part = find("part");
        return p;
    }

    // Of the vertex array bound now, for the buffer bound now.
    void GlRenderer::vertexLayout(GLsizei stride)
    {
        const auto attribute = [&](GLuint index, GLint size, GLenum type, size_t offset)
        {
            ps2_gl::EnableVertexAttribArray(index);
            ps2_gl::VertexAttribPointer(index, size, type, GL_FALSE, stride, reinterpret_cast<const void *>(offset));
        };
        attribute(0, 3, GL_FLOAT, offsetof(Vertex, x));
        attribute(1, 4, GL_UNSIGNED_BYTE, offsetof(Vertex, rgba));
        attribute(2, 3, GL_FLOAT, offsetof(Vertex, s));
        attribute(3, 1, GL_FLOAT, offsetof(Vertex, fog));
        attribute(4, 4, GL_FLOAT, offsetof(Vertex, bounds));
        if (stride != static_cast<GLsizei>(sizeof(BlendVertex)))
            return;
        constexpr size_t before = offsetof(BlendVertex, before);
        attribute(5, 4, GL_FLOAT, before + offsetof(ps2_blend::Before, x));
        attribute(6, 4, GL_UNSIGNED_BYTE, before + offsetof(ps2_blend::Before, rgba));
        attribute(7, 2, GL_FLOAT, before + offsetof(ps2_blend::Before, fog));
    }

    void GlRenderer::setUp()
    {
        m_ready = true;
        if (m_attach)
            m_attach();
#if defined(MHF_GLES)
        const char *extensions = reinterpret_cast<const char *>(ps2_gl::GetString(GL_EXTENSIONS));
        m_twoOutputs = extensions && std::strstr(extensions, "GL_EXT_blend_func_extended");
#endif
        if (std::getenv("PS2X_GS_ONE_OUTPUT"))
            m_twoOutputs = false;
        std::fprintf(stderr, "[gsgl] %s, scale %d%s\n", reinterpret_cast<const char *>(ps2_gl::GetString(GL_RENDERER)), m_scale,
                     m_twoOutputs ? "" : ", blending in two draws");
        m_program = makeProgram(kVertexShader);
        ps2_gl::GenVertexArrays(1, &m_vertexArray);
        ps2_gl::BindVertexArray(m_vertexArray);
        ps2_gl::GenBuffers(1, &m_vertexBuffer);
        ps2_gl::BindBuffer(GL_ARRAY_BUFFER, m_vertexBuffer);
        vertexLayout(sizeof(Vertex));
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
        if (m_pack)
            for (int u = 0; u < 2; ++u)
                for (int v = 0; v < 2; ++v)
                {
                    GLuint &sampler = m_packSamplers[u][v];
                    ps2_gl::GenSamplers(1, &sampler);
                    ps2_gl::SamplerParameteri(sampler, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
                    ps2_gl::SamplerParameteri(sampler, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
                    ps2_gl::SamplerParameteri(sampler, GL_TEXTURE_WRAP_S, u ? GL_CLAMP_TO_EDGE : GL_REPEAT);
                    ps2_gl::SamplerParameteri(sampler, GL_TEXTURE_WRAP_T, v ? GL_CLAMP_TO_EDGE : GL_REPEAT);
                    if (m_pack->Anisotropy() > 1)
                        ps2_gl::SamplerParameteri(sampler, 0x84FE, m_pack->Anisotropy()); // GL_TEXTURE_MAX_ANISOTROPY
                }
        while (ps2_gl::GetError() != GL_NO_ERROR) // a card without anisotropic filtering
            ;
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
            deleteTexture(t.texture);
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
            deleteTexture(d.texture);
        for (auto &[page, t] : m_targets)
            if (t.attachedDepth == d.texture)
                t.attachedDepth = 0;
        d.width = width;
        d.height = height;
        d.texture = makeTexture(GL_DEPTH_COMPONENT32F, width * static_cast<uint32_t>(m_scale), height * static_cast<uint32_t>(m_scale), GL_DEPTH_COMPONENT, GL_FLOAT);
        d.fresh = true;
        return d;
    }

    // What local memory holds, into the target (stretched to its scale).
    void GlRenderer::loadTarget(Target &t)
    {
        t.stale = false;
        if (t.touched && m_wantedRate.load(std::memory_order_relaxed) > 30)
            m_records[t.fbp].loaded = true;
        t.touched = false;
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
        deleteTexture(source);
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
                deleteTexture(m_storeTexture);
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
                const bool here = written[(first + i) % kPages];
                hit |= here;
                t.touched |= here && i / t.fbw * (t.psm == GS_PSM_CT16 || t.psm == GS_PSM_CT16S ? 64u : 32u) < m_shownRows;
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
        uint64_t newest = 0;
        drawn = false;
        for (uint32_t y = 0; y < down; ++y)
        {
            const bool spill = ps2_pages::spills(tbp, psm, 0u, 0u, (std::min(width, stride * l.pageW) - 1u) % l.pageW, std::min(height - y * l.pageH, l.pageH) - 1u);
            for (uint32_t x = 0; x < across + (spill ? 1u : 0u); ++x)
            {
                const uint32_t page = (tbp / 32u + y * stride + x) % kPages;
                newest = std::max(newest, m_pageWrites[page]);
                drawn |= m_drawnPages[page];
            }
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

    // The image a texture is drawn with: the texture pack's when it is there.
    UsedTexture GlRenderer::used(TextureImage &image)
    {
        UsedTexture out;
        out.texture = image.texture;
        if (image.pack.image == 0u)
            return out;
        if (!image.packTexture)
        {
            bool failed = false;
            const std::shared_ptr<const GSPackImage> loaded = m_pack->Get(image.pack.image, failed);
            if (!loaded)
            {
                out.waiting = !failed;
                if (failed)
                    image.pack.image = 0;
                return out;
            }
            const GLsizei levels = static_cast<GLsizei>(loaded->levels.size());
            image.packTexture = makeTexture(GL_RGBA8, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE);
            for (GLsizei i = 0; i < levels; ++i)
            {
                const GLsizei width = std::max(static_cast<GLsizei>(loaded->width) >> i, 1), height = std::max(static_cast<GLsizei>(loaded->height) >> i, 1);
                const std::vector<uint8_t> &pixels = loaded->levels[static_cast<size_t>(i)];
                if (loaded->compressed)
                    ps2_gl::CompressedTexImage2D(GL_TEXTURE_2D, i, loaded->compressed, width, height, 0, static_cast<GLsizei>(pixels.size()), pixels.data());
                else
                    ps2_gl::TexImage2D(GL_TEXTURE_2D, i, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
            }
            if (levels > 1)
                ps2_gl::TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, levels - 1);
            else if (!loaded->compressed && m_pack->MakeLevels())
            {
                ps2_gl::TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 1000);
                ps2_gl::GenerateMipmap(GL_TEXTURE_2D);
            }
            m_pack->Forget(image.pack.image);
            if (ps2_gl::GetError() != GL_NO_ERROR)
            {
                warn("a texture pack's image that this graphics card cannot use");
                deleteTexture(std::exchange(image.packTexture, 0u));
                image.pack.image = 0;
                return out;
            }
        }
        out.texture = image.packTexture;
        out.part[0] = static_cast<float>(image.pack.x);
        out.part[1] = static_cast<float>(image.pack.y);
        out.part[2] = static_cast<float>(image.pack.width);
        out.part[3] = static_cast<float>(image.pack.height);
        return out;
    }

    UsedTexture GlRenderer::texture(const GSDrawState &state, const uint32_t *palette, uint64_t paletteKey)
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
        uint64_t part = 0;
        if (m_pack && !drawn)
            part = ((state.context.clamp & 0xAu) != 0u ? state.context.clamp : 0u) ^ (((state.context.tex1 >> 6) & 7u) >= 2u ? ((state.context.tex1 >> 2) & 7u) << 61 : 0u);
        const TextureKey key{tex.tbp0, tex.tbw, tex.psm, width, height, palette ? 0u : texa, palette ? paletteKey : 0u, part};
        TextureSlot &slot = m_slots[key];
        slot.frame = m_frame;
        if (slot.checked < writes || slot.checked == 0u)
        {
            ++m_statHashed;
            slot.content = hashOf(tex.tbp0, tex.tbw, tex.psm, width, height) ^ (palette ? paletteKey * 0x9E3779B97F4A7C15ull : texa * 0xD6E8FEB86659FD93ull) ^
                           part * 0xC2B2AE3D27D4EB4Full;
            slot.checked = writes;
        }
        TextureImage &image = m_images[slot.content];
        image.frame = m_frame;
        if (image.texture)
            return used(image);
        const ReadFn read = reader(tex.psm);
        if (!read)
        {
            warn("a texture format");
            return {};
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
        if (m_pack && !drawn)
            image.pack = m_pack->Find(state, m_vram, palette);
        return used(image);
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
            if (m_lastTexture.texture != 0u && m_lastClamp == c.clamp && m_lastWrites == m_writes && m_lastPalette == paletteKey && std::memcmp(&m_lastTex0, &c.tex0, sizeof(GSTex0Reg)) == 0 &&
                palette)
                ;
            else
            {
                m_lastTexture = texture(s, palette, paletteKey);
                m_lastClamp = c.clamp;
                m_lastTex0 = c.tex0;
                m_lastPalette = paletteKey;
                m_lastWrites = m_writes;
            }
            state.texture = m_lastTexture.texture;
            std::memcpy(state.part, m_lastTexture.part, sizeof(state.part));
            if (!palette || m_lastTexture.waiting)
                m_lastTexture = {};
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
                if (m_detail > 1 && u1 <= texW + 1.0f && u0 < texW - 1.0f)
                    bounds[2] = std::min(bounds[2], texW - 0.5f);
                if (m_detail > 1 && v1 <= texH + 1.0f && v0 < texH - 1.0f)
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
                    if (m_detail == 1)
                        return std::ceil(p);
                    const float whole = std::round(p);
                    if (std::fabs(p - whole) < 0.07f && !squeezed)
                        return whole;
                    const float laid = std::round(p * 1.25f);
                    return squeezed && std::fabs(p * 1.25f - laid) < 0.2f ? laid * 0.8f : p;
                };
                const float step = p1 - p0 > 0.0f ? (c1 - c0) / (p1 - p0) : 0.0f, shift = m_detail == 1 ? 0.5f : 0.0f;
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
            // The game also puts a picture of its own back this way, behind the pause and its hints: only a movie has the IPU at work.
            const bool movie = s.prim.tme && c.tex0.tbw == 8u && (c.tex0.psm == GS_PSM_CT32 || c.tex0.psm == GS_PSM_CT24) && moviePlays();
            if (left > 1.0f || right < kWidth - 1.0f || movie)
                for (size_t i = firstVertex; i < m_vertices.size(); ++i)
                    m_vertices[i].x = narrowed(m_vertices[i].x);
        }
        m_runs.back().count = static_cast<uint32_t>(m_vertices.size()) - m_runs.back().first;
        if (m_wantedRate.load(std::memory_order_relaxed) > 30)
            record(m_runs.back(), s, firstVertex, fromVu);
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
        for (const Run &run : m_runs)
        {
            const State &s = run.state;
            const uint32_t equation = s.alpha;
            if (s.blend && ((equation >> 4) & 3u) == 1u)
                warn("blending by the destination's alpha");
            if (s.blend && (equation & 3u) == 1u && ((equation >> 2) & 3u) != 1u && (equation >> 6) == 1u)
                warn("a destination made brighter");
        }
        drawRuns(m_runs, m_program, m_scale, true, [&](const State &s)
                 {
                     Target &t = target(s.fbp, s.fbw, s.fpsm, s.scissor[3] + 1u);
                     Depth *d = s.zbp != kNoDepth ? &depth(s.zbp, t.width, t.height) : nullptr;
                     const GLuint depthTexture = d ? d->texture : 0u;
                     ps2_gl::BindFramebuffer(GL_FRAMEBUFFER, t.framebuffer);
                     if (depthTexture && t.attachedDepth != depthTexture)
                     {
                         ps2_gl::FramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, depthTexture, 0);
                         t.attachedDepth = depthTexture;
                     }
                     if (d && std::exchange(d->fresh, false)) // farthest, until the game clears it itself
                     {
                         ps2_gl::Disable(GL_SCISSOR_TEST);
                         ps2_gl::DepthMask(GL_TRUE);
                         ps2_gl::ClearDepth(0.0);
                         ps2_gl::Clear(GL_DEPTH_BUFFER_BIT);
                         ps2_gl::Enable(GL_SCISSOR_TEST);
                     }
                     ps2_gl::Viewport(0, 0, static_cast<GLsizei>(t.width) * m_scale, static_cast<GLsizei>(t.height) * m_scale);
                     ps2_gl::Uniform2f(m_program.size, static_cast<float>(t.width), static_cast<float>(t.height));
                     return std::pair<int, int>{0, 0};
                 });
        m_runs.clear();
        m_vertices.clear();
        if (const GLenum error = ps2_gl::GetError(); error != GL_NO_ERROR)
            warn(("OpenGL error " + std::to_string(error)).c_str());
    }

    // With the vertex array bound. `bind` sets the framebuffer, the viewport and the size for a run, and says where the
    // framebuffer's corner is in the console's picture. `alphaMatters`: something reads the alpha that is written.
    template <typename Bind>
    void GlRenderer::drawRuns(const std::vector<Run> &runs, const Program &program, int scale, bool alphaMatters, Bind &&bind)
    {
        ps2_gl::UseProgram(program.id);
        ps2_gl::ActiveTexture(GL_TEXTURE0);
        ps2_gl::Uniform1i(program.image, 0);
        ps2_gl::Enable(GL_SCISSOR_TEST);
        for (const Run &run : runs)
        {
            const State &s = run.state;
            if (run.count == 0u)
                continue;
            const auto [left, top] = bind(s);
            const int x0 = s.scissor[0] - left, y0 = s.scissor[1] - top;
            ps2_gl::Scissor(x0 * scale, y0 * scale, std::max(s.scissor[2] + 1 - s.scissor[0], 0) * scale, std::max(s.scissor[3] + 1 - s.scissor[1], 0) * scale);
            if (s.zbp != kNoDepth)
            {
                ps2_gl::Enable(GL_DEPTH_TEST);
                ps2_gl::DepthFunc(s.depthTest == 1u ? GL_ALWAYS : s.depthTest == 2u ? GL_GEQUAL : GL_GREATER);
            }
            else
                ps2_gl::Disable(GL_DEPTH_TEST);

            // result = (A - B) * C + D over Cs, Cd and 0: a multiplier for each of Cs and Cd.
            float source[4] = {1.0f, 0.0f, 0.0f, -1.0f};
            bool factorInAlpha = false;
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
                    source[3] = 128.0f;
                if (sourceFactor == -1 && !sourceOne)
                {
                    source[1] = 1.0f;
                    equation = GL_FUNC_REVERSE_SUBTRACT;
                }
                if (destFactor == 0)
                    dest = destOne ? GL_ONE : GL_ZERO;
                else if (destFactor == 1)
                    dest = destOne ? GL_ONE : GL_SRC1_ALPHA;
                else if (destOne)
                    dest = GL_ONE_MINUS_SRC1_ALPHA;
                else
                {
                    dest = GL_SRC1_ALPHA;
                    equation = GL_FUNC_SUBTRACT;
                }
                if (!m_twoOutputs && dest != GL_ZERO && dest != GL_ONE)
                {
                    factorInAlpha = true;
                    dest = dest == GL_SRC1_ALPHA ? GL_SRC_ALPHA : GL_ONE_MINUS_SRC_ALPHA;
                }
                ps2_gl::Enable(GL_BLEND);
                ps2_gl::BlendEquationSeparate(equation, GL_FUNC_ADD);
                ps2_gl::BlendFuncSeparate(GL_ONE, dest, GL_ONE, GL_ZERO);
            }
            else
                ps2_gl::Disable(GL_BLEND);
            ps2_gl::Uniform4fv(program.source, 1, source);
            ps2_gl::Uniform1i(program.perPixel, s.pabe);
            ps2_gl::Uniform1i(program.force, s.fba);
            ps2_gl::Uniform1i(program.fogged, s.fog);
            ps2_gl::Uniform3f(program.fogColor, s.fogColor[0], s.fogColor[1], s.fogColor[2]);
            ps2_gl::Uniform1i(program.textured, s.textured && s.texture ? 1 : 0);
            if (s.textured && s.texture)
            {
                ps2_gl::BindTexture(GL_TEXTURE_2D, s.texture);
                ps2_gl::BindSampler(0, s.part[2] > 0.0f ? m_packSamplers[s.wrap[0] != 0u][s.wrap[1] != 0u] : m_samplers[s.linear][s.wrap[0] == 1u][s.wrap[1] == 1u]);
                ps2_gl::Uniform4f(program.part, s.part[0], s.part[1], s.part[2], s.part[3]);
                ps2_gl::Uniform2f(program.texture, s.texW, s.texH);
                ps2_gl::Uniform4f(program.region, s.regionMin[0], s.regionMin[1], s.regionMax[0], s.regionMax[1]);
                ps2_gl::Uniform2i(program.wrap, s.wrap[0], s.wrap[1]);
                ps2_gl::Uniform1i(program.linear, s.linear);
                ps2_gl::Uniform1i(program.function, s.tfx);
                ps2_gl::Uniform1i(program.alpha, s.tcc);
            }
            const auto draw = [&](int keepsFailing, bool color, bool alpha, bool depthWrite)
            {
                if (!color && !alpha && !depthWrite)
                    return;
                ps2_gl::Uniform3i(program.test, s.alphaMode, s.alphaRef, keepsFailing);
                if (!m_twoOutputs)
                {
                    // The alpha the console writes, before the depth changes; then the colour, blended by its factor.
                    if (factorInAlpha && alpha && alphaMatters && (s.colorMask & 8u))
                    {
                        ps2_gl::Uniform1i(program.factorInAlpha, 0);
                        ps2_gl::ColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_TRUE);
                        ps2_gl::DepthMask(GL_FALSE);
                        ps2_gl::DrawArrays(GL_TRIANGLES, static_cast<GLint>(run.first), static_cast<GLsizei>(run.count));
                    }
                    ps2_gl::Uniform1i(program.factorInAlpha, factorInAlpha);
                    alpha = alpha && !factorInAlpha;
                }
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
    }

#include "gs_gl_between.inl"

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
        if (m_wantedRate.load(std::memory_order_relaxed) > 30)
            m_records[c.frame.fbp].loaded = true;
    }

    void GlRenderer::Present(const GSPresentationRequest &display)
    {
        if (!m_ready)
            setUp();
        flush();
        ++m_frame;
        moviePlays();
        // Textures not drawn for two seconds go.
        if (m_frame % 60u == 0u)
        {
            std::erase_if(m_slots, [&](const auto &slot) { return slot.second.frame + 120u < m_frame; });
            for (auto it = m_images.begin(); it != m_images.end();)
            {
                if (it->second.frame + 120u < m_frame)
                {
                    deleteTexture(it->second.texture);
                    if (it->second.packTexture)
                        deleteTexture(it->second.packTexture);
                    it = m_images.erase(it);
                }
                else
                    ++it;
            }
            m_lastTexture = {};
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
                m_shownRows = y + height;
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
                        deleteTexture(front.texture);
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
                {
                    std::lock_guard<std::mutex> lock(m_frontMutex);
                    front.serial = ++m_serial;
                    m_newest = index;
                }
                pushStep(display, t, x, y, width, height);
            }
        }

        m_narrow = m_wantedNarrow.load();
        // Drawn again to be shown, what the game drew itself is only there for the game to read, or if it cannot be drawn again.
        m_detail = m_wantedScale.load();
        if (const int wanted = m_wantedRate.load() > 30 ? std::min(m_detail, 2) : m_detail; wanted != m_scale)
        {
            for (auto &[page, t] : m_targets)
            {
                storeTarget(t);
                deleteTexture(t.texture);
                ps2_gl::DeleteFramebuffers(1, &t.framebuffer);
            }
            for (auto &[page, d] : m_depths)
                deleteTexture(d.texture);
            m_targets.clear();
            m_depths.clear();
            m_scale = wanted;
        }
    }

}

std::unique_ptr<GSGpuRenderer> MakeGSGlRenderer(int scale, const std::function<void *(const char *)> &find, std::function<void()> attach)
{
    if (!ps2_gl::load(find))
        return nullptr;
    return std::make_unique<GlRenderer>(scale, std::move(attach));
}
