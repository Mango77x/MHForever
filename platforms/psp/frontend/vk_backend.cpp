#include "vk_backend.hpp"

#include "ge.hpp"
#include "hud_layout.hpp"
#include "mhf/psp/host_threads.hpp"
#include "smaa_shaders.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <map>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace mhf::psp {

namespace vk {
#include "vk_shaders.inc"
} // namespace vk

namespace {

// GE registers used here (see platforms/psp/gpu/ge.cpp).
enum Reg : std::uint32_t {
    kVertexType = 0x12, kTextureMapEnable = 0x1E, kFogEnable = 0x1F, kAlphaBlendEnable = 0x21,
    kAlphaTestEnable = 0x22, kZTestEnable = 0x23, kStencilTestEnable = 0x24, kShadeMode = 0x50,
    kFramebufPtr = 0x9C, kFramebufWidth = 0x9D, kTexAddr0 = 0xA0, kTexBufWidth0 = 0xA8, kClutAddr = 0xB0,
    kClutAddrUpper = 0xB1, kTexSize0 = 0xB8, kTexMode = 0xC2, kTexFormat = 0xC3, kClutFormat = 0xC5,
    kTexFilter = 0xC6, kTexWrap = 0xC7, kTexFunc = 0xC9, kTexEnvColor = 0xCA, kFogColor = 0xCF,
    kFramebufPixFormat = 0xD2, kClearMode = 0xD3, kScissor1 = 0xD4, kScissor2 = 0xD5, kMinZ = 0xD6, kMaxZ = 0xD7,
    kAlphaTest = 0xDB, kZTest = 0xDE, kBlendMode = 0xDF, kBlendFixedA = 0xE0, kBlendFixedB = 0xE1,
    kZWriteDisable = 0xE7, kMaskRgb = 0xE8, kMaskAlpha = 0xE9,
};

// The registers that change how a primitive is drawn; a draw with the same values joins the batch before it.
constexpr std::array<std::uint32_t, 36> kStateRegs = {
    kVertexType, kTextureMapEnable, kFogEnable, kAlphaBlendEnable, kAlphaTestEnable, kZTestEnable,
    kStencilTestEnable, kShadeMode, kFramebufPtr, kFramebufWidth, kTexAddr0, kTexBufWidth0, kClutAddr,
    kClutAddrUpper, kTexSize0, kTexMode, kTexFormat, kClutFormat, kTexFilter, kTexWrap, kTexFunc, kTexEnvColor,
    kFogColor, kFramebufPixFormat, kClearMode, kScissor1, kScissor2, kMinZ, kMaxZ, kAlphaTest, kZTest, kBlendMode,
    kBlendFixedA, kBlendFixedB, kZWriteDisable, kMaskRgb,
};
using DrawKey = std::array<std::uint32_t, kStateRegs.size() + 2>;

constexpr int kFrames = 3; // command buffers in flight
constexpr VkDeviceSize kArenaChunk = 8u << 20u;
constexpr std::size_t kMaxTargets = 48;
constexpr VkFormat kColorFormat = VK_FORMAT_R8G8B8A8_UNORM;

struct GpuVertex {
    float x, y, z, inv_w;
    float u, v;
    std::uint8_t color[4];
    std::uint8_t spec[4];
    float fog;
};
static_assert(sizeof(GpuVertex) == 36);

// Matches the push constants of vk_shaders/draw.*.
struct DrawConstants {
    float uv_xform[4];
    float target[2];
    float zrange[2];
    float env[4];
    float fog_color[4];
    std::int32_t tex[4];   // enable, function, rgba, doubled
    std::int32_t misc[4];  // clear, fog, zrange, alpha function
    std::int32_t alpha[4]; // reference, mask
};
static_assert(sizeof(DrawConstants) == 112);

// Matches the push constants of vk_shaders/smaa.glsl (the picture's metrics: 1 / width, 1 / height, width, height) and
// vk_shaders/blur.* (uv_off, uv_scale, dir, dim).
struct PostConstants {
    float v[8];
};
static_assert(sizeof(PostConstants) == 32);

std::uint8_t to_byte(float v) { return static_cast<std::uint8_t>(std::clamp(v, 0.0f, 255.0f) + 0.5f); }

void unpack_rgb(std::uint32_t c, float out[4]) {
    out[0] = static_cast<float>(c & 0xFFu) / 255.0f;
    out[1] = static_cast<float>((c >> 8u) & 0xFFu) / 255.0f;
    out[2] = static_cast<float>((c >> 16u) & 0xFFu) / 255.0f;
    out[3] = 1.0f;
}

std::uint32_t expand(std::uint32_t v, int bits) {
    return bits == 4 ? v * 17u : bits == 5 ? (v << 3u) | (v >> 2u) : (v << 2u) | (v >> 4u);
}

// A framebuffer pixel (2 or 4 bytes, in the GE's format) as RGBA8.
std::uint32_t framebuffer_pixel(const std::uint8_t *p, std::uint32_t format) {
    if (format == 3) {
        std::uint32_t c;
        std::memcpy(&c, p, 4);
        return c;
    }
    std::uint16_t v;
    std::memcpy(&v, p, 2);
    std::uint32_t r, g, b, a;
    if (format == 0) { r = expand(v & 31u, 5); g = expand((v >> 5u) & 63u, 6); b = expand((v >> 11u) & 31u, 5); a = 255; }
    else if (format == 1) { r = expand(v & 31u, 5); g = expand((v >> 5u) & 31u, 5); b = expand((v >> 10u) & 31u, 5); a = (v & 0x8000u) ? 255u : 0u; }
    else { r = expand(v & 15u, 4); g = expand((v >> 4u) & 15u, 4); b = expand((v >> 8u) & 15u, 4); a = expand(v >> 12u, 4); }
    return r | (g << 8u) | (b << 16u) | (a << 24u);
}

// An RGBA8 pixel written in a framebuffer format (2 or 4 bytes).
void pack_pixel(const std::uint8_t *p, std::uint32_t format, std::uint8_t *out) {
    if (format == 3) {
        std::memcpy(out, p, 4);
        return;
    }
    std::uint16_t v;
    if (format == 0) v = static_cast<std::uint16_t>((p[0] >> 3) | ((p[1] >> 2) << 5) | ((p[2] >> 3) << 11));
    else if (format == 1) v = static_cast<std::uint16_t>((p[0] >> 3) | ((p[1] >> 3) << 5) | ((p[2] >> 3) << 10) | ((p[3] >> 7) << 15));
    else v = static_cast<std::uint16_t>((p[0] >> 4) | ((p[1] >> 4) << 4) | ((p[2] >> 4) << 8) | ((p[3] >> 4) << 12));
    std::memcpy(out, &v, 2);
}

VkBlendFactor blend_factor(std::uint32_t f, bool source_side, std::uint32_t fixed, bool &uses_constant) {
    switch (f) {
    case 0: return source_side ? VK_BLEND_FACTOR_DST_COLOR : VK_BLEND_FACTOR_SRC_COLOR;
    case 1: return source_side ? VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR : VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;
    case 2: return VK_BLEND_FACTOR_SRC_ALPHA;
    case 3: return VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    case 4: return VK_BLEND_FACTOR_DST_ALPHA;
    case 5: return VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;
    case 6: return VK_BLEND_FACTOR_SRC_ALPHA;           // 2 * src alpha: approximated, as the OpenGL renderer does
    case 7: return VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA; // 1 - 2 * src alpha: approximated
    case 8: return VK_BLEND_FACTOR_DST_ALPHA;
    case 9: return VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;
    default:
        if ((fixed & 0xFFFFFFu) == 0xFFFFFFu) return VK_BLEND_FACTOR_ONE;
        if ((fixed & 0xFFFFFFu) == 0) return VK_BLEND_FACTOR_ZERO;
        uses_constant = true;
        return VK_BLEND_FACTOR_CONSTANT_COLOR;
    }
}

// What a draw pipeline is made for; the rest is dynamic state or push constants.
struct PipelineKey {
    std::uint8_t blend{}, src{}, dst{}, op{}, write_mask{0xF}, depth_test{}, depth_compare{}, depth_write{};
    [[nodiscard]] std::uint64_t packed() const {
        return std::uint64_t{blend} | std::uint64_t{src} << 8u | std::uint64_t{dst} << 16u | std::uint64_t{op} << 24u |
               std::uint64_t{write_mask} << 32u | std::uint64_t{depth_test} << 40u |
               std::uint64_t{depth_compare} << 48u | std::uint64_t{depth_write} << 56u;
    }
};

using Clock = std::chrono::steady_clock;

double microseconds_since(Clock::time_point start) {
    return std::chrono::duration<double, std::micro>(Clock::now() - start).count();
}

class VulkanBackend final : public gpu::Backend {
public:
    VulkanBackend(vk::Context &context, vk::Presenter *presenter, int scale, psprecomp::GuestMemory &memory,
                  TextureFilter filter, OverlayImage *overlay, LiveSettings *live)
        : c_(&context), presenter_(presenter), api_(c_->api), dev_(c_->device), memory_(memory),
          scale_(std::clamp(scale, 1, 10)), overlay_(overlay), live_(live != nullptr ? live : &own_live_) {
        if (live == nullptr) own_live_.texture_filter.store(filter);
    }
    ~VulkanBackend() override;

    bool init();

    void triangle(const gpu::Ge &ge, const gpu::Vertex &a, const gpu::Vertex &b, const gpu::Vertex &c) override {
        prepare(ge);
        const bool flat = (ge.reg(kShadeMode) & 1u) == 0;
        push(a, flat ? &c : nullptr);
        push(b, flat ? &c : nullptr);
        push(c, nullptr);
    }

    void draw_started(const gpu::DrawInfo &draw) override {
        ++draw_serial_;
        if (draw.layer != draw_layer_) draw_batch(); // a batch holds draws of one layer (HudLayout places 2D by it)
        draw_layer_ = draw.layer;
    }

    void sprite(const gpu::Ge &ge, const gpu::Vertex &a, const gpu::Vertex &b) override {
        prepare(ge);
        gpu::Vertex tl = b, tr = b, bl = b, br = b;
        tl.x = a.x; tl.y = a.y; tl.u = a.u; tl.v = a.v;
        tr.x = b.x; tr.y = a.y; tr.u = b.u; tr.v = a.v;
        bl.x = a.x; bl.y = b.y; bl.u = a.u; bl.v = b.v;
        // A 2D sprite whose second corner is up and right (or down and left) of its first shows its texture turned a
        // quarter (as the PSP draws it, issue #77): the other two corners swap their texture coordinates.
        if (through_ && ((a.x < b.x && a.y > b.y) || (a.x > b.x && a.y < b.y))) {
            std::swap(tr.u, bl.u);
            std::swap(tr.v, bl.v);
        }
        for (gpu::Vertex *v : {&tl, &tr, &bl, &br}) v->w = 1.0f;
        push(tl, nullptr);
        push(tr, nullptr);
        push(bl, nullptr);
        push(tr, nullptr);
        push(br, nullptr);
        push(bl, nullptr);
    }

    void block_transfer(std::uint32_t src, std::uint32_t src_stride, std::uint32_t sx, std::uint32_t sy, std::uint32_t dst,
                        std::uint32_t dst_stride, std::uint32_t dx, std::uint32_t dy, std::uint32_t width,
                        std::uint32_t height, std::uint32_t bpp) override;
    void flush() override;
    void present(std::uint32_t address, std::uint32_t stride, std::uint32_t pixel_format) override;

    // While the menu is up it is drawn again every refresh, even when the game shows nothing new (as with OpenGL).
    [[nodiscard]] std::optional<Clock::time_point> next_wakeup() const override {
        if (overlay_ == nullptr || failed_) return std::nullopt;
        std::lock_guard lock(overlay_->mutex);
        if (overlay_->continuous) return last_show_ + std::chrono::milliseconds(16);
        return std::nullopt;
    }
    void tick() override;

private:
    // ---- memory
    struct Buffer {
        VkBuffer buffer{};
        VkDeviceMemory memory{};
        std::uint8_t *mapped{};
        VkDeviceSize size{};
    };
    struct Image {
        VkImage image{};
        VkDeviceMemory memory{};
        VkImageView view{};
        std::uint32_t width{}, height{};
        VkFormat format{};
    };
    struct Slice {
        VkBuffer buffer{};
        VkDeviceSize offset{};
        std::uint8_t *data{};
    };
    // Host-visible memory for one frame's vertices, uploads and readbacks, recycled when the frame is done.
    struct Arena {
        std::vector<Buffer> chunks;
        std::size_t chunk{};
        VkDeviceSize used{};
        VkDeviceSize total{};
    };
    struct Frame {
        VkCommandPool pool{};
        VkCommandBuffer upload{}, main{};
        VkFence fence{};
        VkSemaphore acquired{};
        bool submitted{};
        std::uint64_t serial{};
        Arena arena;
        std::vector<VkDescriptorPool> descriptor_pools;
        std::size_t descriptor_pool{};
        std::vector<std::function<void()>> garbage; // run once the frame's work is done
    };
    struct Target {
        std::uint32_t address{}, stride{}, width{}, height{}, format{};
        Image color, depth;
        VkFramebuffer framebuffer{};
        std::uint64_t last_draw{}, last_use{}, copied{};
        bool cannot_grow{}; // it could not be made taller: drawn into at the height it has
        [[nodiscard]] std::uint32_t bytes_per_pixel() const { return format == 3 ? 4u : 2u; }
        [[nodiscard]] std::uint32_t end() const { return address + stride * height * bytes_per_pixel(); }
    };
    struct CachedTexture {
        Image image;
        std::uint64_t hash{};
        std::uint64_t texels{}; // the hash of its bytes alone (Ge::texture_hash)
        std::uint64_t checked_frame{~0ull};
        std::uint64_t checked_clut{~0ull};
        std::uint64_t last_use{};
    };
    struct Setup {
        Target *target{};
        VkImageView texture{};
        bool textured{};
        bool through{};
        PipelineKey pipeline;
        float blend_constant[4]{};
        VkRect2D scissor{};
        DrawConstants constants{};
        std::uint32_t sampler{};
        // For the HUD size and widescreen (place_batch): the batch as HudLayout asks for it, whether the game filters its
        // texture, and what tells a 3D overlay or a figure (HudLayout::note_3d).
        HudLayout::Batch2d layout;
        bool game_linear{}, overlay{}, skinned{};
    };

    bool create_buffer(VkDeviceSize size, VkBufferUsageFlags usage, bool host, Buffer &out);
    void destroy_buffer(Buffer &b);
    bool create_image(std::uint32_t w, std::uint32_t h, VkFormat format, VkImageUsageFlags usage, VkImageAspectFlags aspect,
                      Image &out);
    void destroy_image(Image &image);
    void discard_image(Image &image); // destroyed once the GPU is done with it
    void keep_palette(std::uint64_t texture, std::uint64_t key);
    Slice allocate(VkDeviceSize size, VkDeviceSize align = 16);

    bool create_pipelines();
    VkPipeline pipeline_for(const PipelineKey &key);
    void save_pipeline_cache(bool now);
    VkPipeline make_pipeline(const PipelineKey &key);
    VkDescriptorSet descriptor_for(VkImageView view, VkSampler sampler);

    bool begin_frame();
    bool submit(bool wait, bool presenting = false, std::uint32_t image_index = 0);
    void barrier(VkCommandBuffer cmd);
    void initialize_layout(VkCommandBuffer cmd, VkImage image, VkImageAspectFlags aspect);
    void end_pass();
    void begin_pass(Target &target);

    Target &target_for(std::uint32_t address, std::uint32_t stride, std::uint32_t format, std::uint32_t needed_height);
    bool allocate_target(Target &rt, std::uint32_t height);
    void destroy_target(Target &rt);
    Target *find_target(std::uint32_t vram_offset, bool drawn_only);
    VkImageView texture_for(const gpu::Ge &ge, float uv_xform[4]);
    const Image *copy_of(Target &rt);

    void prepare(const gpu::Ge &ge);
    void apply_state(const gpu::Ge &ge);
    void push(const gpu::Vertex &v, const gpu::Vertex *color_from);
    void draw_batch();
    void place_batch(std::uint32_t &sampler, VkRect2D &scissor);

    void upload_rect(Target &rt, std::uint32_t x, std::uint32_t y, std::uint32_t w, std::uint32_t h);
    void copy_to_ram(Target &from, std::uint32_t src, std::uint32_t sx, std::uint32_t sy, std::uint32_t dst,
                     std::uint32_t dst_stride, std::uint32_t dx, std::uint32_t dy, std::uint32_t width, std::uint32_t height);
    void copy_shown_to_vram(Target *shown);
    void show(const Image *picture, float uv_max_x, float uv_max_y, float aspect);
    void count_picture(bool handed_over, double before_swap_us);
    void dump(const Image &picture, std::uint32_t w, std::uint32_t h);
    void read_back();
    void finish_flip();
    void apply_live_scale();

    // ---- post-processing (docs/05-runtime-hle.md §6): SMAA on the 3D of a picture before the 2D over it, and the
    // in-game menu's blurred background, as the OpenGL renderer does them. Made on first use.
    [[nodiscard]] static bool screen_sized(const Target &rt) {
        return rt.width >= 480u && rt.width <= 512u && rt.height >= 272u && rt.height <= 274u;
    }
    VkShaderModule shader_module(const std::uint32_t *code, std::size_t bytes);
    bool ensure_post();
    VkPipeline make_post_pipeline(VkShaderModule vs, VkShaderModule fs, VkRenderPass pass);
    bool make_post_framebuffer(const Image &image, VkFramebuffer &out);
    void drop_framebuffer(VkFramebuffer &fb);
    void post_draw(VkRenderPass pass, VkFramebuffer framebuffer, VkExtent2D area, VkPipeline pipeline,
                   const VkDescriptorSet *sets, std::uint32_t count, const PostConstants &constants);
    bool ensure_smaa(std::uint32_t w, std::uint32_t h);
    void drop_smaa_targets();
    void apply_smaa(Target &rt);
    const Image *blur(const Image &picture, float uv_max_x, float uv_max_y, float aspect, VkExtent2D window);

    vk::Context *c_;
    vk::Presenter *presenter_; // nullptr: nothing is shown (tests)
    const vk::Api &api_;
    VkDevice dev_;
    psprecomp::GuestMemory &memory_;
    int scale_;
    OverlayImage *overlay_;
    LiveSettings own_live_;
    LiveSettings *live_;

    VkFormat depth_format_{};
    VkRenderPass target_pass_{};
    VkDescriptorSetLayout set_layout_{};
    VkPipelineLayout draw_layout_{};
    VkShaderModule draw_vs_{}, draw_fs_{};
    VkPipelineCache cache_{};
    std::string cache_path_;
    bool cache_dirty_{};
    Clock::time_point cache_saved_{};
    std::unordered_map<std::uint64_t, VkPipeline> pipelines_;
    std::array<VkSampler, 8> samplers_{}; // linear 1, clamp s 2, clamp t 4
    std::array<Frame, kFrames> frames_{};
    int current_frame_{};
    std::uint64_t serial_{};
    bool recording_{};
    bool failed_{};
    bool failed_logged_{};
    std::map<std::pair<VkImageView, VkSampler>, VkDescriptorSet> descriptors_; // this frame's

    std::map<std::uint32_t, Target> targets_;
    Target *open_target_{}; // the render pass being recorded into
    // What the draws of the open render pass have bound and set: a draw records only what changed, as the OpenGL renderer
    // sends only that. Drivers do work for every bind, the same as before or not. Forgotten when a pass begins.
    struct Bound {
        bool valid{};
        VkPipeline pipeline{};
        VkDescriptorSet set{};
        VkBuffer vertices{};
        VkRect2D scissor{};
        float blend_constant[4]{};
        DrawConstants constants{};
    } bound_;
    std::unordered_map<std::uint64_t, CachedTexture> textures_;
    static constexpr std::size_t kPalettesKept = 16;
    std::unordered_map<std::uint64_t, std::vector<std::uint64_t>> palettes_; // keep_palette: a texture's keys, one a palette
    Image fallback_texture_, copy_image_, upload_image_, display_image_, overlay_image_, readback_image_;
    Buffer readback_buffer_;
    struct PendingReadback {
        bool active{};
        std::uint64_t serial{};
        std::uint32_t address{}, stride{}, format{}, width{}, height{};
    } pending_readback_;
    std::uint64_t overlay_generation_{~0ull};
    bool overlay_visible_{};
    Clock::time_point overlay_shown_at_{};
    Clock::time_point last_show_{};
    // Frame pacing (the Video tab's measurement): what the calls that can wait took since the last picture.
    struct Cost {
        double image_wait_us{}, submit_us{}, present_us{}, gpu_wait_us{};
        [[nodiscard]] double sum() const { return image_wait_us + submit_us + present_us + gpu_wait_us; }
    } cost_;
    FramePacingTotals pacing_totals_;
    bool redraw_only_ = false; // show() draws the same picture again (tick): not counted
    // The last picture shown, for tick: a render target (by its address) or display_image_.
    struct {
        bool target{};
        std::uint32_t address{};
        float aspect{HudLayout::kPspAspect}; // the shape it was shown at (widescreen)
    } last_picture_;

    // the batch being gathered
    std::vector<GpuVertex> batch_;
    Setup setup_;
    Target *current_{};
    // What a framebuffer that cannot have a render target (too large for the GPU, or no memory) draws into: nothing,
    // its draws are dropped. Such framebuffers are not tried again until the internal resolution changes.
    Target unusable_;
    std::unordered_set<std::uint32_t> unusable_addresses_;
    HudLayout hud_; // HUD size and widescreen: where the game's 2D goes, as the OpenGL renderer places it
    std::uint32_t draw_layer_{gpu::DrawInfo::kNoLayer}, batch_layer_{gpu::DrawInfo::kNoLayer}; // of the draw under way, of the batch
    DrawKey state_key_{};
    bool have_state_{};
    std::uint64_t draw_serial_{}, prepared_serial_{~0ull};
    bool through_{};
    float tex_width_{1}, tex_height_{1};
    std::uint64_t frame_{1}; // flips so far, from 1
    std::uint64_t shown_{};
    std::uint64_t draws_this_frame_{};

    // post-processing
    VkRenderPass post_pass_{};          // one color image, cleared: SMAA's edges and weights, the blur
    VkPipelineLayout post_layout_{};    // up to three images (set_layout_ each), PostConstants
    std::vector<VkShaderModule> post_modules_;
    // SMAA 1x (enhancement, off by default; LiveSettings::smaa): the visible 480x272 of a screen-sized target is copied
    // into smaa_color_, its edges and blending weights worked out, and the blended picture drawn back into the target.
    VkPipeline smaa_edge_{}, smaa_weight_{}, smaa_blend_{};
    Image smaa_area_, smaa_search_, smaa_color_, smaa_edges_, smaa_weights_;
    VkFramebuffer smaa_edges_fb_{}, smaa_weights_fb_{};
    bool smaa_ready_{}, smaa_failed_{};
    std::uint32_t smaa_scene_address_{};
    std::uint64_t smaa_scene_frame_{}, smaa_done_frame_{}; // the flip whose 3D was drawn, whose SMAA ran
    // The in-game menu's background: the picture shrunk, cropped to the window's shape, blurred and darkened.
    static constexpr std::uint32_t kBlurW = 320, kBlurH = 180;
    VkPipeline blur_pipeline_{};
    Image blur_[2];
    VkFramebuffer blur_fb_[2]{};
    bool blur_failed_{};
    bool blur_ready_{}; // blur_ was made from the last picture, for a window of blur_window_: a redraw (tick) keeps it
    VkExtent2D blur_window_{};
};

// ---------------------------------------------------------------- memory

bool VulkanBackend::create_buffer(VkDeviceSize size, VkBufferUsageFlags usage, bool host, Buffer &out) {
    auto info = vk::make<VkBufferCreateInfo>(VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO);
    info.size = size;
    info.usage = usage;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (!vk::check(api_.vkCreateBuffer(dev_, &info, nullptr, &out.buffer), "vkCreateBuffer")) return false;
    VkMemoryRequirements req{};
    api_.vkGetBufferMemoryRequirements(dev_, out.buffer, &req);
    const std::uint32_t type = host ? c_->memory_type(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                                                              VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                                      VK_MEMORY_PROPERTY_HOST_CACHED_BIT)
                                    : c_->memory_type(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    auto alloc = vk::make<VkMemoryAllocateInfo>(VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO);
    alloc.allocationSize = req.size;
    alloc.memoryTypeIndex = type;
    if (type == UINT32_MAX || !vk::check(api_.vkAllocateMemory(dev_, &alloc, nullptr, &out.memory), "vkAllocateMemory")) {
        api_.vkDestroyBuffer(dev_, out.buffer, nullptr);
        out = {};
        return false;
    }
    api_.vkBindBufferMemory(dev_, out.buffer, out.memory, 0);
    if (host) {
        void *p = nullptr;
        if (!vk::check(api_.vkMapMemory(dev_, out.memory, 0, VK_WHOLE_SIZE, 0, &p), "vkMapMemory")) {
            destroy_buffer(out);
            return false;
        }
        out.mapped = static_cast<std::uint8_t *>(p);
    }
    out.size = size;
    return true;
}

void VulkanBackend::destroy_buffer(Buffer &b) {
    if (b.buffer != VK_NULL_HANDLE) api_.vkDestroyBuffer(dev_, b.buffer, nullptr);
    if (b.memory != VK_NULL_HANDLE) api_.vkFreeMemory(dev_, b.memory, nullptr);
    b = {};
}

bool VulkanBackend::create_image(std::uint32_t w, std::uint32_t h, VkFormat format, VkImageUsageFlags usage,
                                 VkImageAspectFlags aspect, Image &out) {
    auto info = vk::make<VkImageCreateInfo>(VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO);
    info.imageType = VK_IMAGE_TYPE_2D;
    info.format = format;
    info.extent = {std::max(w, 1u), std::max(h, 1u), 1};
    info.mipLevels = 1;
    info.arrayLayers = 1;
    info.samples = VK_SAMPLE_COUNT_1_BIT;
    info.tiling = VK_IMAGE_TILING_OPTIMAL;
    info.usage = usage;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (!vk::check(api_.vkCreateImage(dev_, &info, nullptr, &out.image), "vkCreateImage")) return false;
    VkMemoryRequirements req{};
    api_.vkGetImageMemoryRequirements(dev_, out.image, &req);
    auto alloc = vk::make<VkMemoryAllocateInfo>(VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO);
    alloc.allocationSize = req.size;
    alloc.memoryTypeIndex = c_->memory_type(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (alloc.memoryTypeIndex == UINT32_MAX) alloc.memoryTypeIndex = c_->memory_type(req.memoryTypeBits, 0);
    if (!vk::check(api_.vkAllocateMemory(dev_, &alloc, nullptr, &out.memory), "vkAllocateMemory (image)")) {
        api_.vkDestroyImage(dev_, out.image, nullptr);
        out = {};
        return false;
    }
    api_.vkBindImageMemory(dev_, out.image, out.memory, 0);
    auto view = vk::make<VkImageViewCreateInfo>(VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO);
    view.image = out.image;
    view.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view.format = format;
    view.subresourceRange = {aspect, 0, 1, 0, 1};
    if (!vk::check(api_.vkCreateImageView(dev_, &view, nullptr, &out.view), "vkCreateImageView")) {
        destroy_image(out);
        return false;
    }
    out.width = w;
    out.height = h;
    out.format = format;
    return true;
}

void VulkanBackend::destroy_image(Image &image) {
    if (image.view != VK_NULL_HANDLE) api_.vkDestroyImageView(dev_, image.view, nullptr);
    if (image.image != VK_NULL_HANDLE) api_.vkDestroyImage(dev_, image.image, nullptr);
    if (image.memory != VK_NULL_HANDLE) api_.vkFreeMemory(dev_, image.memory, nullptr);
    image = {};
}

// Another entry of a texture drawn with several palettes: past kPalettesKept, the one unused for longest goes (as the
// OpenGL renderer's keep_palette).
void VulkanBackend::keep_palette(std::uint64_t texture, std::uint64_t key) {
    std::vector<std::uint64_t> &keys = palettes_[texture];
    std::erase_if(keys, [&](std::uint64_t k) { return textures_.count(k) == 0; });
    if (keys.size() >= kPalettesKept) {
        const auto oldest = std::min_element(keys.begin(), keys.end(), [&](std::uint64_t a, std::uint64_t b) {
            return textures_.at(a).last_use < textures_.at(b).last_use;
        });
        if (textures_.at(*oldest).last_use + 1 < frame_) { // all in use: one more
            discard_image(textures_.at(*oldest).image);    // destroyed once the GPU is done with it
            textures_.erase(*oldest);
            keys.erase(oldest);
        }
    }
    keys.push_back(key);
}

void VulkanBackend::discard_image(Image &image) {
    if (image.image == VK_NULL_HANDLE) return;
    Image gone = image;
    image = {};
    // Views of it may sit in this frame's descriptor cache: forget them before the handle can be reused.
    for (auto i = descriptors_.begin(); i != descriptors_.end();) {
        if (i->first.first == gone.view) i = descriptors_.erase(i);
        else ++i;
    }
    frames_[static_cast<std::size_t>(current_frame_)].garbage.push_back([this, gone]() mutable { destroy_image(gone); });
}

VulkanBackend::Slice VulkanBackend::allocate(VkDeviceSize size, VkDeviceSize align) {
    Arena &a = frames_[static_cast<std::size_t>(current_frame_)].arena;
    for (;;) {
        if (a.chunk < a.chunks.size()) {
            Buffer &b = a.chunks[a.chunk];
            const VkDeviceSize at = (a.used + align - 1) / align * align;
            if (at + size <= b.size) {
                a.used = at + size;
                a.total += size;
                return {b.buffer, at, b.mapped + at};
            }
            ++a.chunk;
            a.used = 0;
            continue;
        }
        Buffer b;
        if (!create_buffer(std::max(kArenaChunk, size), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
                                                            VK_BUFFER_USAGE_TRANSFER_DST_BIT, true, b)) {
            return {};
        }
        a.chunks.push_back(b);
        a.chunk = a.chunks.size() - 1;
        a.used = 0;
    }
}

// ---------------------------------------------------------------- set-up

bool VulkanBackend::init() {
    for (const VkFormat f : {VK_FORMAT_D32_SFLOAT, VK_FORMAT_X8_D24_UNORM_PACK32, VK_FORMAT_D24_UNORM_S8_UINT, VK_FORMAT_D16_UNORM}) {
        if (c_->format_supports(f, VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT)) {
            depth_format_ = f;
            break;
        }
    }
    if (depth_format_ == VK_FORMAT_UNDEFINED) {
        std::fprintf(stderr, "[vulkan] no depth format\n");
        return false;
    }
    for (Frame &f : frames_) {
        auto pool = vk::make<VkCommandPoolCreateInfo>(VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO);
        pool.queueFamilyIndex = c_->queue_family;
        if (!vk::check(api_.vkCreateCommandPool(dev_, &pool, nullptr, &f.pool), "vkCreateCommandPool")) return false;
        auto alloc = vk::make<VkCommandBufferAllocateInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO);
        alloc.commandPool = f.pool;
        alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        alloc.commandBufferCount = 2;
        VkCommandBuffer cmds[2]{};
        if (!vk::check(api_.vkAllocateCommandBuffers(dev_, &alloc, cmds), "vkAllocateCommandBuffers")) return false;
        f.upload = cmds[0];
        f.main = cmds[1];
        auto fence = vk::make<VkFenceCreateInfo>(VK_STRUCTURE_TYPE_FENCE_CREATE_INFO);
        if (!vk::check(api_.vkCreateFence(dev_, &fence, nullptr, &f.fence), "vkCreateFence")) return false;
        auto sem = vk::make<VkSemaphoreCreateInfo>(VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO);
        if (!vk::check(api_.vkCreateSemaphore(dev_, &sem, nullptr, &f.acquired), "vkCreateSemaphore")) return false;
    }
    for (std::uint32_t i = 0; i < samplers_.size(); ++i) {
        auto s = vk::make<VkSamplerCreateInfo>(VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO);
        s.magFilter = s.minFilter = (i & 1u) != 0 ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
        s.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        s.addressModeU = (i & 2u) != 0 ? VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE : VK_SAMPLER_ADDRESS_MODE_REPEAT;
        s.addressModeV = (i & 4u) != 0 ? VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE : VK_SAMPLER_ADDRESS_MODE_REPEAT;
        s.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        s.maxLod = 0.0f;
        if (!vk::check(api_.vkCreateSampler(dev_, &s, nullptr, &samplers_[i]), "vkCreateSampler")) return false;
    }
    if (!create_pipelines()) return false;
    if (!begin_frame()) return false;
    // A white texel for draws whose texture cannot be had, and the screen copy's images.
    const VkImageUsageFlags sampled = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    if (!create_image(1, 1, kColorFormat, sampled, VK_IMAGE_ASPECT_COLOR_BIT, fallback_texture_) ||
        !create_image(480, 272, kColorFormat, sampled, VK_IMAGE_ASPECT_COLOR_BIT, readback_image_) ||
        !create_buffer(480u * 272u * 4u, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true, readback_buffer_)) {
        return false;
    }
    Frame &f = frames_[static_cast<std::size_t>(current_frame_)];
    initialize_layout(f.main, fallback_texture_.image, VK_IMAGE_ASPECT_COLOR_BIT);
    initialize_layout(f.main, readback_image_.image, VK_IMAGE_ASPECT_COLOR_BIT);
    VkClearColorValue white{{1.0f, 1.0f, 1.0f, 1.0f}};
    const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    api_.vkCmdClearColorImage(f.main, fallback_texture_.image, VK_IMAGE_LAYOUT_GENERAL, &white, 1, &range);
    barrier(f.main);
    std::fprintf(stderr, "[vulkan] renderer ready: scale %d, depth format %d%s\n", scale_, static_cast<int>(depth_format_),
                 presenter_ != nullptr ? "" : ", off screen");
    return true;
}

VulkanBackend::~VulkanBackend() {
    if (dev_ == nullptr) return;
    // Nothing more is recorded: what was not submitted is dropped, and everything is freed at once.
    open_target_ = nullptr;
    api_.vkDeviceWaitIdle(dev_);
    for (auto &[address, rt] : targets_) {
        if (rt.framebuffer != VK_NULL_HANDLE) api_.vkDestroyFramebuffer(dev_, rt.framebuffer, nullptr);
        destroy_image(rt.color);
        destroy_image(rt.depth);
    }
    targets_.clear();
    for (Frame &f : frames_) {
        for (auto &g : f.garbage) g();
        f.garbage.clear();
        for (Buffer &b : f.arena.chunks) destroy_buffer(b);
        for (VkDescriptorPool p : f.descriptor_pools) api_.vkDestroyDescriptorPool(dev_, p, nullptr);
        if (f.pool != VK_NULL_HANDLE) api_.vkDestroyCommandPool(dev_, f.pool, nullptr);
        if (f.fence != VK_NULL_HANDLE) api_.vkDestroyFence(dev_, f.fence, nullptr);
        if (f.acquired != VK_NULL_HANDLE) api_.vkDestroySemaphore(dev_, f.acquired, nullptr);
    }
    for (auto &[key, t] : textures_) destroy_image(t.image);
    for (Image *i : {&fallback_texture_, &copy_image_, &upload_image_, &display_image_, &overlay_image_, &readback_image_}) {
        destroy_image(*i);
    }
    destroy_buffer(readback_buffer_);
    for (VkFramebuffer fb : {smaa_edges_fb_, smaa_weights_fb_, blur_fb_[0], blur_fb_[1]}) {
        if (fb != VK_NULL_HANDLE) api_.vkDestroyFramebuffer(dev_, fb, nullptr);
    }
    for (Image *i : {&smaa_area_, &smaa_search_, &smaa_color_, &smaa_edges_, &smaa_weights_, &blur_[0], &blur_[1]}) destroy_image(*i);
    for (VkPipeline p : {smaa_edge_, smaa_weight_, smaa_blend_, blur_pipeline_}) {
        if (p != VK_NULL_HANDLE) api_.vkDestroyPipeline(dev_, p, nullptr);
    }
    for (VkShaderModule m : post_modules_) api_.vkDestroyShaderModule(dev_, m, nullptr);
    if (post_layout_ != VK_NULL_HANDLE) api_.vkDestroyPipelineLayout(dev_, post_layout_, nullptr);
    if (post_pass_ != VK_NULL_HANDLE) api_.vkDestroyRenderPass(dev_, post_pass_, nullptr);
    for (auto &[key, p] : pipelines_) api_.vkDestroyPipeline(dev_, p, nullptr);
    for (VkSampler s : samplers_) {
        if (s != VK_NULL_HANDLE) api_.vkDestroySampler(dev_, s, nullptr);
    }
    for (VkShaderModule m : {draw_vs_, draw_fs_}) {
        if (m != VK_NULL_HANDLE) api_.vkDestroyShaderModule(dev_, m, nullptr);
    }
    save_pipeline_cache(true);
    if (cache_ != VK_NULL_HANDLE) api_.vkDestroyPipelineCache(dev_, cache_, nullptr);
    if (draw_layout_ != VK_NULL_HANDLE) api_.vkDestroyPipelineLayout(dev_, draw_layout_, nullptr);
    if (set_layout_ != VK_NULL_HANDLE) api_.vkDestroyDescriptorSetLayout(dev_, set_layout_, nullptr);
    if (target_pass_ != VK_NULL_HANDLE) api_.vkDestroyRenderPass(dev_, target_pass_, nullptr);
}

bool VulkanBackend::create_pipelines() {
    const auto module = [&](const std::uint32_t *code, std::size_t bytes, VkShaderModule &out) {
        auto info = vk::make<VkShaderModuleCreateInfo>(VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO);
        info.codeSize = bytes;
        info.pCode = code;
        return vk::check(api_.vkCreateShaderModule(dev_, &info, nullptr, &out), "vkCreateShaderModule");
    };
    if (!module(vk::kDrawVertSpirv, sizeof vk::kDrawVertSpirv, draw_vs_) ||
        !module(vk::kDrawFragSpirv, sizeof vk::kDrawFragSpirv, draw_fs_)) {
        return false;
    }
    VkDescriptorSetLayoutBinding binding{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    auto set = vk::make<VkDescriptorSetLayoutCreateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO);
    set.bindingCount = 1;
    set.pBindings = &binding;
    if (!vk::check(api_.vkCreateDescriptorSetLayout(dev_, &set, nullptr, &set_layout_), "vkCreateDescriptorSetLayout")) return false;
    const auto layout = [&](std::uint32_t push_size, VkPipelineLayout &out) {
        VkPushConstantRange range{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, push_size};
        auto info = vk::make<VkPipelineLayoutCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO);
        info.setLayoutCount = 1;
        info.pSetLayouts = &set_layout_;
        info.pushConstantRangeCount = 1;
        info.pPushConstantRanges = &range;
        return vk::check(api_.vkCreatePipelineLayout(dev_, &info, nullptr, &out), "vkCreatePipelineLayout");
    };
    if (!layout(sizeof(DrawConstants), draw_layout_)) return false;

    // Render targets stay in the GENERAL layout, so that drawing, sampling and copies need only barriers between them.
    VkAttachmentDescription attachments[2]{};
    attachments[0].format = kColorFormat;
    attachments[0].samples = VK_SAMPLE_COUNT_1_BIT;
    attachments[0].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    attachments[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    attachments[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    attachments[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    attachments[0].initialLayout = attachments[0].finalLayout = VK_IMAGE_LAYOUT_GENERAL;
    attachments[1] = attachments[0];
    attachments[1].format = depth_format_;
    VkAttachmentReference color_ref{0, VK_IMAGE_LAYOUT_GENERAL}, depth_ref{1, VK_IMAGE_LAYOUT_GENERAL};
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &color_ref;
    subpass.pDepthStencilAttachment = &depth_ref;
    auto pass = vk::make<VkRenderPassCreateInfo>(VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO);
    pass.attachmentCount = 2;
    pass.pAttachments = attachments;
    pass.subpassCount = 1;
    pass.pSubpasses = &subpass;
    if (!vk::check(api_.vkCreateRenderPass(dev_, &pass, nullptr, &target_pass_), "vkCreateRenderPass")) return false;

    // Pipelines compiled in earlier runs (MHF_VK_PIPELINE_CACHE=<file>), used only when the file's header names this
    // driver and device; the driver checks the rest.
    auto cache = vk::make<VkPipelineCacheCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO);
    std::vector<char> data;
    if (const char *path = std::getenv("MHF_VK_PIPELINE_CACHE")) {
        cache_path_ = path;
        if (std::FILE *f = std::fopen(path, "rb")) {
            char chunk[65536];
            for (std::size_t n; (n = std::fread(chunk, 1, sizeof chunk, f)) > 0;) data.insert(data.end(), chunk, chunk + n);
            std::fclose(f);
        }
        VkPipelineCacheHeaderVersionOne header{};
        if (data.size() >= sizeof header) std::memcpy(&header, data.data(), sizeof header);
        const VkPhysicalDeviceProperties &device = c_->properties;
        if (data.size() < sizeof header || header.headerSize < sizeof header || header.headerSize > data.size() ||
            header.headerVersion != VK_PIPELINE_CACHE_HEADER_VERSION_ONE || header.vendorID != device.vendorID ||
            header.deviceID != device.deviceID ||
            std::memcmp(header.pipelineCacheUUID, device.pipelineCacheUUID, VK_UUID_SIZE) != 0) {
            data.clear(); // another driver's, or not a cache at all: start empty
        }
    }
    cache.initialDataSize = data.size();
    cache.pInitialData = data.empty() ? nullptr : data.data();
    if (api_.vkCreatePipelineCache(dev_, &cache, nullptr, &cache_) != VK_SUCCESS) {
        cache.initialDataSize = 0;
        cache.pInitialData = nullptr;
        if (api_.vkCreatePipelineCache(dev_, &cache, nullptr, &cache_) != VK_SUCCESS) cache_ = VK_NULL_HANDLE;
    }
    if (!data.empty()) std::fprintf(stderr, "[vulkan] pipeline cache: %zu bytes from %s\n", data.size(), cache_path_.c_str());
    return true;
}

VkPipeline VulkanBackend::make_pipeline(const PipelineKey &key) {
    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, draw_vs_, "main", nullptr};
    stages[1] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, draw_fs_, "main", nullptr};
    VkVertexInputBindingDescription binding{0, sizeof(GpuVertex), VK_VERTEX_INPUT_RATE_VERTEX};
    const VkVertexInputAttributeDescription attributes[5] = {
        {0, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(GpuVertex, x)},
        {1, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(GpuVertex, u)},
        {2, 0, VK_FORMAT_R8G8B8A8_UNORM, offsetof(GpuVertex, color)},
        {3, 0, VK_FORMAT_R8G8B8A8_UNORM, offsetof(GpuVertex, spec)},
        {4, 0, VK_FORMAT_R32_SFLOAT, offsetof(GpuVertex, fog)},
    };
    auto input = vk::make<VkPipelineVertexInputStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO);
    input.vertexBindingDescriptionCount = 1;
    input.pVertexBindingDescriptions = &binding;
    input.vertexAttributeDescriptionCount = 5;
    input.pVertexAttributeDescriptions = attributes;
    auto assembly = vk::make<VkPipelineInputAssemblyStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO);
    assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    auto viewport = vk::make<VkPipelineViewportStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO);
    viewport.viewportCount = 1;
    viewport.scissorCount = 1;
    auto raster = vk::make<VkPipelineRasterizationStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO);
    raster.depthClampEnable = c_->features.depthClamp ? VK_TRUE : VK_FALSE; // as GL_DEPTH_CLAMP
    raster.polygonMode = VK_POLYGON_MODE_FILL;
    raster.cullMode = VK_CULL_MODE_NONE;
    raster.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    raster.lineWidth = 1.0f;
    auto multisample = vk::make<VkPipelineMultisampleStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO);
    multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    auto depth = vk::make<VkPipelineDepthStencilStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO);
    static constexpr VkCompareOp compares[8] = {VK_COMPARE_OP_NEVER, VK_COMPARE_OP_ALWAYS, VK_COMPARE_OP_EQUAL,
                                                VK_COMPARE_OP_NOT_EQUAL, VK_COMPARE_OP_LESS, VK_COMPARE_OP_LESS_OR_EQUAL,
                                                VK_COMPARE_OP_GREATER, VK_COMPARE_OP_GREATER_OR_EQUAL};
    depth.depthTestEnable = key.depth_test;
    depth.depthWriteEnable = key.depth_write;
    depth.depthCompareOp = compares[key.depth_compare & 7u];
    static constexpr VkBlendOp ops[6] = {VK_BLEND_OP_ADD, VK_BLEND_OP_SUBTRACT, VK_BLEND_OP_REVERSE_SUBTRACT,
                                         VK_BLEND_OP_MIN, VK_BLEND_OP_MAX, VK_BLEND_OP_MAX};
    VkPipelineColorBlendAttachmentState blend{};
    blend.blendEnable = key.blend;
    blend.srcColorBlendFactor = static_cast<VkBlendFactor>(key.src);
    blend.dstColorBlendFactor = static_cast<VkBlendFactor>(key.dst);
    blend.colorBlendOp = ops[std::min<std::uint32_t>(key.op, 5u)];
    // The source alpha is written as it is (the PSP keeps no blended alpha).
    blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
    blend.alphaBlendOp = VK_BLEND_OP_ADD;
    blend.colorWriteMask = key.write_mask;
    auto blending = vk::make<VkPipelineColorBlendStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO);
    blending.attachmentCount = 1;
    blending.pAttachments = &blend;
    const VkDynamicState dynamic_states[3] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_BLEND_CONSTANTS};
    auto dynamic = vk::make<VkPipelineDynamicStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO);
    dynamic.dynamicStateCount = 3;
    dynamic.pDynamicStates = dynamic_states;
    auto info = vk::make<VkGraphicsPipelineCreateInfo>(VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO);
    info.stageCount = 2;
    info.pStages = stages;
    info.pVertexInputState = &input;
    info.pInputAssemblyState = &assembly;
    info.pViewportState = &viewport;
    info.pRasterizationState = &raster;
    info.pMultisampleState = &multisample;
    info.pDepthStencilState = &depth;
    info.pColorBlendState = &blending;
    info.pDynamicState = &dynamic;
    info.layout = draw_layout_;
    info.renderPass = target_pass_;
    VkPipeline p{};
    if (!vk::check(api_.vkCreateGraphicsPipelines(dev_, cache_, 1, &info, nullptr, &p), "vkCreateGraphicsPipelines")) {
        return VK_NULL_HANDLE;
    }
    return p;
}

VkPipeline VulkanBackend::pipeline_for(const PipelineKey &key) {
    const auto packed = key.packed();
    if (const auto it = pipelines_.find(packed); it != pipelines_.end()) return it->second;
    const auto started = Clock::now();
    const VkPipeline p = make_pipeline(key);
    const double ms = std::chrono::duration<double, std::milli>(Clock::now() - started).count();
    if (ms > 20.0) std::fprintf(stderr, "[vulkan] pipeline %zu took %.0f ms\n", pipelines_.size() + 1, ms);
    pipelines_.emplace(packed, p);
    cache_dirty_ = true;
    return p;
}

// Writes the pipeline cache when new pipelines were made, at most every few seconds (a program that is killed never
// runs its destructors).
void VulkanBackend::save_pipeline_cache(bool now) {
    if (cache_path_.empty() || cache_ == VK_NULL_HANDLE || !cache_dirty_) return;
    if (!now && Clock::now() - cache_saved_ < std::chrono::seconds(5)) return;
    cache_saved_ = Clock::now();
    std::size_t size = 0;
    if (api_.vkGetPipelineCacheData(dev_, cache_, &size, nullptr) != VK_SUCCESS || size == 0) return;
    std::vector<char> data(size);
    if (api_.vkGetPipelineCacheData(dev_, cache_, &size, data.data()) != VK_SUCCESS) return; // grew meanwhile: next time
    const std::string temp = cache_path_ + ".tmp";
    std::FILE *f = std::fopen(temp.c_str(), "wb");
    if (f == nullptr) return;
    const bool written = std::fwrite(data.data(), 1, size, f) == size;
    std::error_code error;
    if (std::fclose(f) == 0 && written) {
        std::filesystem::rename(temp, cache_path_, error); // replaces the old file, also on Windows
        if (!error) cache_dirty_ = false;
    }
    if (cache_dirty_) std::filesystem::remove(temp, error);
}

VkDescriptorSet VulkanBackend::descriptor_for(VkImageView view, VkSampler sampler) {
    if (const auto it = descriptors_.find({view, sampler}); it != descriptors_.end()) return it->second;
    Frame &f = frames_[static_cast<std::size_t>(current_frame_)];
    VkDescriptorSet set{};
    for (;;) {
        if (f.descriptor_pool >= f.descriptor_pools.size()) {
            VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1024};
            auto info = vk::make<VkDescriptorPoolCreateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO);
            info.maxSets = 1024;
            info.poolSizeCount = 1;
            info.pPoolSizes = &size;
            VkDescriptorPool pool{};
            if (!vk::check(api_.vkCreateDescriptorPool(dev_, &info, nullptr, &pool), "vkCreateDescriptorPool")) return VK_NULL_HANDLE;
            f.descriptor_pools.push_back(pool);
        }
        auto alloc = vk::make<VkDescriptorSetAllocateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO);
        alloc.descriptorPool = f.descriptor_pools[f.descriptor_pool];
        alloc.descriptorSetCount = 1;
        alloc.pSetLayouts = &set_layout_;
        if (api_.vkAllocateDescriptorSets(dev_, &alloc, &set) == VK_SUCCESS) break;
        ++f.descriptor_pool; // full: the next one
    }
    VkDescriptorImageInfo image{sampler, view, VK_IMAGE_LAYOUT_GENERAL};
    auto write = vk::make<VkWriteDescriptorSet>(VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET);
    write.dstSet = set;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    write.pImageInfo = &image;
    api_.vkUpdateDescriptorSets(dev_, 1, &write, 0, nullptr);
    descriptors_.emplace(std::make_pair(view, sampler), set);
    return set;
}

// ---------------------------------------------------------------- command recording

bool VulkanBackend::begin_frame() {
    Frame &f = frames_[static_cast<std::size_t>(current_frame_)];
    if (f.submitted) {
        const auto start = Clock::now();
        api_.vkWaitForFences(dev_, 1, &f.fence, VK_TRUE, UINT64_MAX);
        cost_.gpu_wait_us += microseconds_since(start);
        f.submitted = false;
    }
    api_.vkResetFences(dev_, 1, &f.fence);
    for (auto &g : f.garbage) g();
    f.garbage.clear();
    api_.vkResetCommandPool(dev_, f.pool, 0);
    for (VkDescriptorPool p : f.descriptor_pools) api_.vkResetDescriptorPool(dev_, p, 0);
    f.descriptor_pool = 0;
    descriptors_.clear();
    // Keep what the busiest recent frame needed, give back the rest.
    while (f.arena.chunks.size() > 1 && f.arena.total < (f.arena.chunks.size() - 1) * kArenaChunk / 2) {
        destroy_buffer(f.arena.chunks.back());
        f.arena.chunks.pop_back();
    }
    f.arena.chunk = 0;
    f.arena.used = 0;
    f.arena.total = 0;
    auto begin = vk::make<VkCommandBufferBeginInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO);
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    api_.vkBeginCommandBuffer(f.upload, &begin);
    api_.vkBeginCommandBuffer(f.main, &begin);
    recording_ = true;
    draws_this_frame_ = 0;
    return true;
}

bool VulkanBackend::submit(bool wait, bool presenting, std::uint32_t image_index) {
    draw_batch();
    end_pass();
    Frame &f = frames_[static_cast<std::size_t>(current_frame_)];
    // The uploads recorded for this frame are done before anything of it reads them.
    barrier(f.upload);
    api_.vkEndCommandBuffer(f.upload);
    api_.vkEndCommandBuffer(f.main);
    recording_ = false;
    VkCommandBuffer cmds[2] = {f.upload, f.main};
    auto info = vk::make<VkSubmitInfo>(VK_STRUCTURE_TYPE_SUBMIT_INFO);
    const VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    const VkSemaphore rendered = presenting ? presenter_->rendered(image_index) : VK_NULL_HANDLE;
    if (presenting) {
        info.waitSemaphoreCount = 1;
        info.pWaitSemaphores = &f.acquired;
        info.pWaitDstStageMask = &wait_stage;
        info.signalSemaphoreCount = 1;
        info.pSignalSemaphores = &rendered;
    }
    info.commandBufferCount = 2;
    info.pCommandBuffers = cmds;
    auto start = Clock::now();
    const VkResult r = api_.vkQueueSubmit(c_->queue, 1, &info, f.fence);
    cost_.submit_us += microseconds_since(start);
    if (!vk::check(r, "vkQueueSubmit")) {
        failed_ = true;
        return false;
    }
    f.submitted = true;
    f.serial = ++serial_;
    if (presenting) {
        start = Clock::now();
        if (!presenter_->present(image_index)) failed_ = true;
        cost_.present_us += microseconds_since(start);
    }
    if (wait) {
        start = Clock::now();
        api_.vkWaitForFences(dev_, 1, &f.fence, VK_TRUE, UINT64_MAX);
        cost_.gpu_wait_us += microseconds_since(start);
    }
    current_frame_ = (current_frame_ + 1) % kFrames;
    return begin_frame();
}

// Everything before it is done, and visible to everything after it: the GPU's next commands, and the CPU, which reads
// what was copied into a buffer once the frame's fence is signalled (a fence alone does not make it visible).
void VulkanBackend::barrier(VkCommandBuffer cmd) {
    auto b = vk::make<VkMemoryBarrier>(VK_STRUCTURE_TYPE_MEMORY_BARRIER);
    b.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
    b.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT | VK_ACCESS_HOST_READ_BIT;
    api_.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT | VK_PIPELINE_STAGE_HOST_BIT,
                              0, 1, &b, 0, nullptr, 0, nullptr);
}

void VulkanBackend::initialize_layout(VkCommandBuffer cmd, VkImage image, VkImageAspectFlags aspect) {
    auto b = vk::make<VkImageMemoryBarrier>(VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER);
    b.srcAccessMask = 0;
    b.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    b.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = image;
    b.subresourceRange = {aspect, 0, 1, 0, 1};
    api_.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0,
                              nullptr, 1, &b);
}

void VulkanBackend::end_pass() {
    if (open_target_ == nullptr) return;
    VkCommandBuffer cmd = frames_[static_cast<std::size_t>(current_frame_)].main;
    api_.vkCmdEndRenderPass(cmd);
    barrier(cmd); // what was drawn is read next (a texture, a copy, the screen)
    open_target_ = nullptr;
}

void VulkanBackend::begin_pass(Target &target) {
    if (open_target_ == &target) return;
    end_pass();
    auto info = vk::make<VkRenderPassBeginInfo>(VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO);
    info.renderPass = target_pass_;
    info.framebuffer = target.framebuffer;
    info.renderArea = {{0, 0}, {target.color.width, target.color.height}};
    api_.vkCmdBeginRenderPass(frames_[static_cast<std::size_t>(current_frame_)].main, &info, VK_SUBPASS_CONTENTS_INLINE);
    open_target_ = &target;
    bound_.valid = false;
}

// ---------------------------------------------------------------- render targets

bool VulkanBackend::allocate_target(Target &rt, std::uint32_t height) {
    draw_batch();
    end_pass();
    const std::uint32_t s = static_cast<std::uint32_t>(scale_);
    const std::uint32_t w = rt.width * s, h = height * s;
    const std::uint32_t most = c_->properties.limits.maxImageDimension2D;
    if (w > most || h > most) return false;
    Image color, depth;
    if (!create_image(w, h, kColorFormat,
                      VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                          VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                      VK_IMAGE_ASPECT_COLOR_BIT, color) ||
        !create_image(w, h, depth_format_,
                      VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                          VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                      VK_IMAGE_ASPECT_DEPTH_BIT, depth)) {
        destroy_image(color);
        return false;
    }
    VkImageView views[2] = {color.view, depth.view};
    auto fb = vk::make<VkFramebufferCreateInfo>(VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO);
    fb.renderPass = target_pass_;
    fb.attachmentCount = 2;
    fb.pAttachments = views;
    fb.width = w;
    fb.height = h;
    fb.layers = 1;
    VkFramebuffer framebuffer{};
    if (!vk::check(api_.vkCreateFramebuffer(dev_, &fb, nullptr, &framebuffer), "vkCreateFramebuffer")) {
        destroy_image(color);
        destroy_image(depth);
        return false;
    }
    VkCommandBuffer cmd = frames_[static_cast<std::size_t>(current_frame_)].main;
    initialize_layout(cmd, color.image, VK_IMAGE_ASPECT_COLOR_BIT);
    initialize_layout(cmd, depth.image, VK_IMAGE_ASPECT_DEPTH_BIT);
    const VkClearColorValue black{};
    const VkClearDepthStencilValue far{1.0f, 0};
    const VkImageSubresourceRange color_range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    const VkImageSubresourceRange depth_range{VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
    api_.vkCmdClearColorImage(cmd, color.image, VK_IMAGE_LAYOUT_GENERAL, &black, 1, &color_range);
    api_.vkCmdClearDepthStencilImage(cmd, depth.image, VK_IMAGE_LAYOUT_GENERAL, &far, 1, &depth_range);
    if (rt.framebuffer != VK_NULL_HANDLE) {
        // Keep what was drawn so far when a target grows.
        barrier(cmd);
        const std::uint32_t old_h = std::min(rt.color.height, h);
        VkImageCopy copy{};
        copy.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy.dstSubresource = copy.srcSubresource;
        copy.extent = {w, old_h, 1};
        api_.vkCmdCopyImage(cmd, rt.color.image, VK_IMAGE_LAYOUT_GENERAL, color.image, VK_IMAGE_LAYOUT_GENERAL, 1, &copy);
        copy.srcSubresource.aspectMask = copy.dstSubresource.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
        api_.vkCmdCopyImage(cmd, rt.depth.image, VK_IMAGE_LAYOUT_GENERAL, depth.image, VK_IMAGE_LAYOUT_GENERAL, 1, &copy);
        destroy_target(rt);
    }
    barrier(cmd);
    rt.color = color;
    rt.depth = depth;
    rt.framebuffer = framebuffer;
    rt.height = height;
    return true;
}

void VulkanBackend::destroy_target(Target &rt) {
    if (open_target_ == &rt) end_pass();
    if (rt.framebuffer != VK_NULL_HANDLE) {
        const VkFramebuffer fb = rt.framebuffer;
        frames_[static_cast<std::size_t>(current_frame_)].garbage.push_back([this, fb] { api_.vkDestroyFramebuffer(dev_, fb, nullptr); });
        rt.framebuffer = VK_NULL_HANDLE;
    }
    discard_image(rt.color);
    discard_image(rt.depth);
}

VulkanBackend::Target &VulkanBackend::target_for(std::uint32_t address, std::uint32_t stride, std::uint32_t format,
                                                 std::uint32_t needed_height) {
    stride = std::clamp<std::uint32_t>(stride, 1u, 1024u);
    needed_height = std::clamp<std::uint32_t>(needed_height, 1u, 1024u);
    if (unusable_addresses_.count(address) != 0) return unusable_;
    auto it = targets_.find(address);
    if (it != targets_.end() && (it->second.stride != stride || it->second.format != format)) {
        draw_batch();
        if (current_ == &it->second) current_ = nullptr;
        destroy_target(it->second);
        targets_.erase(it);
        it = targets_.end();
    }
    if (it == targets_.end()) {
        Target rt;
        rt.address = address;
        rt.stride = stride;
        rt.width = stride;
        rt.format = format;
        it = targets_.emplace(address, rt).first;
        const std::uint32_t height = std::max(needed_height, stride >= 480u ? 272u : std::min(stride, 512u));
        if (!allocate_target(it->second, height)) {
            std::fprintf(stderr, "[vulkan] no %ux%u render target for the framebuffer at %06x: what is drawn into it is dropped\n",
                         stride * static_cast<std::uint32_t>(scale_), height * static_cast<std::uint32_t>(scale_), address);
            targets_.erase(it);
            unusable_addresses_.insert(address);
            return unusable_;
        }
        // Bound the number of live targets: drop the least recently used ones.
        while (targets_.size() > kMaxTargets) {
            auto victim = targets_.end();
            for (auto i = targets_.begin(); i != targets_.end(); ++i) {
                if (i != it && (victim == targets_.end() || i->second.last_use < victim->second.last_use)) victim = i;
            }
            if (victim == targets_.end()) break;
            draw_batch();
            if (current_ == &victim->second) current_ = nullptr;
            destroy_target(victim->second);
            targets_.erase(victim);
        }
    } else if (needed_height > it->second.height && !it->second.cannot_grow && !allocate_target(it->second, needed_height)) {
        std::fprintf(stderr, "[vulkan] the render target at %06x cannot grow to %u rows: drawn at %u\n", address, needed_height,
                     it->second.height);
        it->second.cannot_grow = true;
    }
    it->second.last_use = frame_;
    return it->second;
}

VulkanBackend::Target *VulkanBackend::find_target(std::uint32_t vram_offset, bool drawn_only) {
    Target *best = nullptr;
    for (auto &[address, rt] : targets_) {
        if (vram_offset >= rt.address && vram_offset < rt.end() && (!drawn_only || rt.last_draw != 0)) {
            if (best == nullptr || rt.last_draw > best->last_draw) best = &rt;
        }
    }
    return best;
}

// A copy of a whole target (for a draw that samples the target it draws into, or a copy within one target).
const VulkanBackend::Image *VulkanBackend::copy_of(Target &rt) {
    draw_batch();
    end_pass();
    if (copy_image_.width != rt.color.width || copy_image_.height != rt.color.height) {
        discard_image(copy_image_);
        if (!create_image(rt.color.width, rt.color.height, kColorFormat,
                          VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                          VK_IMAGE_ASPECT_COLOR_BIT, copy_image_)) {
            return nullptr;
        }
        initialize_layout(frames_[static_cast<std::size_t>(current_frame_)].main, copy_image_.image, VK_IMAGE_ASPECT_COLOR_BIT);
    }
    VkCommandBuffer cmd = frames_[static_cast<std::size_t>(current_frame_)].main;
    VkImageCopy copy{};
    copy.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.dstSubresource = copy.srcSubresource;
    copy.extent = {rt.color.width, rt.color.height, 1};
    api_.vkCmdCopyImage(cmd, rt.color.image, VK_IMAGE_LAYOUT_GENERAL, copy_image_.image, VK_IMAGE_LAYOUT_GENERAL, 1, &copy);
    barrier(cmd);
    return &copy_image_;
}

// ---------------------------------------------------------------- textures

VkImageView VulkanBackend::texture_for(const gpu::Ge &ge, float uv_xform[4]) {
    const auto info = ge.texture_info();
    tex_width_ = static_cast<float>(info.width);
    tex_height_ = static_cast<float>(info.height);
    uv_xform[0] = 1.0f;
    uv_xform[1] = 1.0f;
    uv_xform[2] = 0.0f;
    uv_xform[3] = 0.0f;
    const bool indexed = info.format >= 4 && info.format <= 7;
    // A texture inside a framebuffer the GE has drawn: sample the render target itself.
    if ((info.address & 0x0F000000u) == 0x04000000u && !indexed) {
        if (Target *rt = find_target(info.address & 0x001FFFFFu, true)) {
            const std::uint32_t offset_pixels = ((info.address & 0x001FFFFFu) - rt->address) / rt->bytes_per_pixel();
            const float ox = static_cast<float>(offset_pixels % rt->stride), oy = static_cast<float>(offset_pixels / rt->stride);
            uv_xform[0] = tex_width_ / static_cast<float>(rt->width);
            uv_xform[1] = tex_height_ / static_cast<float>(rt->height);
            uv_xform[2] = ox / static_cast<float>(rt->width);
            uv_xform[3] = oy / static_cast<float>(rt->height);
            if (rt != current_) {
                if (open_target_ == rt) end_pass();
                return rt->color.view;
            }
            const Image *copy = copy_of(*rt); // reading the target being drawn: sample a copy
            return copy != nullptr ? copy->view : fallback_texture_.view;
        }
    }
    // Decoded textures, cached by parameters and checked against their content once per frame.
    std::uint64_t key = info.address;
    key = key * 1315423911u ^ (static_cast<std::uint64_t>(info.format) << 40u) ^ (static_cast<std::uint64_t>(info.width) << 20u) ^
          info.height ^ (static_cast<std::uint64_t>(info.stride) << 48u) ^ (info.swizzled ? 0x8000000000000000ull : 0u);
    if (indexed) key ^= static_cast<std::uint64_t>(ge.reg(kClutFormat)) * 0x9E3779B97F4A7C15ull;
    // The palette is in the key, as with OpenGL: a texture drawn with several palettes keeps an image for each instead of
    // being decoded again at every switch.
    const std::uint64_t palette = ge.palette_hash();
    if (palette != 0) {
        const std::uint64_t texture = key;
        key ^= palette * 0xC2B2AE3D27D4EB4Full;
        if (textures_.find(key) == textures_.end()) keep_palette(texture, key);
    }
    CachedTexture &t = textures_[key];
    t.last_use = frame_;
    const bool stale = t.image.image == VK_NULL_HANDLE || t.checked_frame != frame_ ||
                       (indexed && t.checked_clut != ge.clut_generation());
    if (!stale) return t.image.view;
    std::uint64_t texels = 0;
    const std::uint64_t hash = ge.texture_hash(&texels);
    // The palette is in the key: only the bytes can have changed. The hash also has the palette memory the texture does not
    // use (a 4-bit texture reads 16 of its colors), which other textures load theirs into.
    const bool changed = palette != 0 ? texels != t.texels : hash != t.hash;
    t.checked_frame = frame_;
    t.checked_clut = ge.clut_generation();
    t.hash = hash;
    t.texels = texels;
    if (t.image.image != VK_NULL_HANDLE && !changed) return t.image.view;
    // New content goes into a new image: the draws recorded so far still read the old one.
    discard_image(t.image);
    const VkDeviceSize bytes = static_cast<VkDeviceSize>(info.width) * info.height * 4u;
    const Slice staging = allocate(bytes, 16);
    if (staging.data == nullptr ||
        !create_image(info.width, info.height, kColorFormat, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                      VK_IMAGE_ASPECT_COLOR_BIT, t.image)) {
        textures_.erase(key);
        return fallback_texture_.view;
    }
    ge.decode_texture(reinterpret_cast<std::uint32_t *>(staging.data));
    VkCommandBuffer cmd = frames_[static_cast<std::size_t>(current_frame_)].upload;
    initialize_layout(cmd, t.image.image, VK_IMAGE_ASPECT_COLOR_BIT);
    VkBufferImageCopy copy{};
    copy.bufferOffset = staging.offset;
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.imageExtent = {info.width, info.height, 1};
    api_.vkCmdCopyBufferToImage(cmd, staging.buffer, t.image.image, VK_IMAGE_LAYOUT_GENERAL, 1, &copy);
    return t.image.view;
}

// ---------------------------------------------------------------- state

void VulkanBackend::prepare(const gpu::Ge &ge) {
    // After an error (a failed submit) the command buffers are not recording any more: nothing is
    // recorded into them, and draw_batch drops the vertices.
    if (failed_) return;
    if (have_state_ && prepared_serial_ == draw_serial_) return; // the same draw: the same state
    prepared_serial_ = draw_serial_;
    DrawKey key{};
    for (std::size_t i = 0; i < kStateRegs.size(); ++i) key[i] = ge.reg(kStateRegs[i]);
    key[kStateRegs.size()] = static_cast<std::uint32_t>(ge.clut_generation());
    key[kStateRegs.size() + 1] = ge.reg(kMaskAlpha);
    if (have_state_ && key == state_key_ && current_ != nullptr) return;
    draw_batch();
    state_key_ = key;
    apply_state(ge);
    have_state_ = true;
}

void VulkanBackend::apply_state(const gpu::Ge &ge) {
    const auto R = [&](std::uint32_t reg) { return ge.reg(reg); };
    Setup s;
    const std::uint32_t fb = R(kFramebufPtr) & 0x1FFFF0u;
    const std::uint32_t stride = R(kFramebufWidth) & 0x7FCu;
    const std::uint32_t format = R(kFramebufPixFormat) & 3u;
    const std::uint32_t sx1 = R(kScissor1) & 0x3FFu, sy1 = (R(kScissor1) >> 10u) & 0x3FFu;
    const std::uint32_t sx2 = R(kScissor2) & 0x3FFu, sy2 = (R(kScissor2) >> 10u) & 0x3FFu;
    Target &rt = target_for(fb, stride == 0 ? 512u : stride, format, sy2 + 1u);
    current_ = &rt;
    rt.last_draw = frame_;
    through_ = (R(kVertexType) & (1u << 23u)) != 0;
    s.target = &rt;
    s.through = through_;

    const bool clear = (R(kClearMode) & 1u) != 0;
    const bool textured = !clear && (R(kTextureMapEnable) & 1u) != 0;
    // SMAA, as the OpenGL renderer runs it: once a flip, on the 3D drawn into a screen-sized target, where the 2D over it
    // (the HUD, text) begins. The batches before were drawn (prepare); a texture this draw takes of the target is copied
    // after it.
    if (!clear && screen_sized(rt)) {
        if (!through_) {
            smaa_scene_address_ = rt.address;
            smaa_scene_frame_ = frame_;
        } else if (live_->smaa.load(std::memory_order_relaxed) && smaa_scene_frame_ == frame_ && smaa_done_frame_ != frame_ &&
                   smaa_scene_address_ == rt.address) {
            smaa_done_frame_ = frame_;
            apply_smaa(rt);
        }
    }
    tex_width_ = tex_height_ = 1.0f;
    DrawConstants &k = s.constants;
    k.uv_xform[0] = k.uv_xform[1] = 1.0f;
    if (textured) {
        s.texture = texture_for(ge, k.uv_xform);
        const TextureSampling sampling = resolve_texture_sampling({
            live_->texture_filter.load(std::memory_order_relaxed),
            (R(kTexFilter) & 0x100u) != 0,
            through_,
        });
        s.game_linear = (R(kTexFilter) & 0x100u) != 0;
        s.layout.self_sampled = s.texture == copy_image_.view;
        s.sampler = (sampling.linear ? 1u : 0u) | ((R(kTexWrap) & 1u) != 0 ? 2u : 0u) | ((R(kTexWrap) & 0x100u) != 0 ? 4u : 0u);
    } else {
        s.texture = fallback_texture_.view;
    }
    s.textured = textured;
    s.layout.target = rt.address;
    s.layout.clear = clear;
    s.layout.textured = textured;
    s.layout.tex_width = tex_width_;
    s.layout.tex_height = tex_height_;
    s.layout.scissor1 = R(kScissor1);
    s.layout.scissor2 = R(kScissor2);
    s.layout.blend = R(kAlphaBlendEnable);
    s.overlay = textured && (R(kZWriteDisable) & 1u) != 0 && (R(kAlphaBlendEnable) & 1u) != 0;
    s.skinned = ((R(kVertexType) >> 9u) & 3u) != 0;

    // Scissor, in the target's pixels at the internal resolution.
    const std::uint32_t sc = static_cast<std::uint32_t>(scale_);
    const std::uint32_t x2 = std::min(sx2, rt.width - 1u), y2 = std::min(sy2, rt.height - 1u);
    if (sx1 > x2 || sy1 > y2) {
        s.scissor = {{0, 0}, {0, 0}};
    } else {
        s.scissor = {{static_cast<std::int32_t>(sx1 * sc), static_cast<std::int32_t>(sy1 * sc)},
                     {(x2 - sx1 + 1u) * sc, (y2 - sy1 + 1u) * sc}};
    }
    k.target[0] = static_cast<float>(rt.width);
    k.target[1] = static_cast<float>(rt.height);
    k.misc[0] = clear ? 1 : 0;
    k.tex[0] = textured ? 1 : 0;

    PipelineKey &p = s.pipeline;
    if (clear) {
        const std::uint32_t cm = R(kClearMode);
        const bool rgb = (cm & 0x100u) != 0, alpha = (cm & 0x200u) != 0, depth = (cm & 0x400u) != 0;
        p.blend = 0;
        p.write_mask = static_cast<std::uint8_t>((rgb ? 7u : 0u) | (alpha ? 8u : 0u));
        p.depth_test = 1;
        p.depth_compare = 1; // always
        p.depth_write = depth ? 1 : 0;
        k.misc[3] = 1;
        setup_ = s;
        return;
    }
    const std::uint32_t func = R(kTexFunc);
    k.tex[1] = static_cast<std::int32_t>(func & 7u);
    k.tex[2] = (func & 0x100u) != 0 ? 1 : 0;
    k.tex[3] = (func & 0x10000u) != 0 ? 1 : 0;
    unpack_rgb(R(kTexEnvColor), k.env);
    k.misc[1] = !through_ && (R(kFogEnable) & 1u) != 0 ? 1 : 0;
    unpack_rgb(R(kFogColor), k.fog_color);
    if ((R(kAlphaTestEnable) & 1u) != 0) {
        const std::uint32_t at = R(kAlphaTest);
        k.misc[3] = static_cast<std::int32_t>(at & 7u);
        k.alpha[0] = static_cast<std::int32_t>((at >> 8u) & 0xFFu);
        k.alpha[1] = static_cast<std::int32_t>((at >> 16u) & 0xFFu);
    } else {
        k.misc[3] = 1;
    }
    const std::uint32_t minz = R(kMinZ) & 0xFFFFu, maxz = R(kMaxZ) & 0xFFFFu;
    k.misc[2] = !through_ && maxz != 0 && (minz != 0 || maxz != 0xFFFFu) ? 1 : 0;
    k.zrange[0] = static_cast<float>(minz);
    k.zrange[1] = static_cast<float>(maxz);

    if ((R(kZTestEnable) & 1u) != 0) {
        p.depth_test = 1;
        p.depth_compare = static_cast<std::uint8_t>(R(kZTest) & 7u);
        p.depth_write = (R(kZWriteDisable) & 1u) == 0 ? 1 : 0;
    }
    if ((R(kAlphaBlendEnable) & 1u) != 0) {
        const std::uint32_t mode = R(kBlendMode);
        bool constant_a = false, constant_b = false;
        const std::uint32_t fix_a = R(kBlendFixedA), fix_b = R(kBlendFixedB);
        const VkBlendFactor src = blend_factor(mode & 0xFu, true, fix_a, constant_a);
        VkBlendFactor dst = blend_factor((mode >> 4u) & 0xFu, false, fix_b, constant_b);
        std::uint32_t constant = constant_a ? fix_a : fix_b;
        if (constant_a && constant_b && (fix_a & 0xFFFFFFu) != (fix_b & 0xFFFFFFu)) {
            // One constant color only: B = 1 - A is the usual case.
            dst = VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_COLOR;
            constant = fix_a;
        }
        unpack_rgb(constant, s.blend_constant);
        p.blend = 1;
        p.src = static_cast<std::uint8_t>(src);
        p.dst = static_cast<std::uint8_t>(dst);
        p.op = static_cast<std::uint8_t>(std::min<std::uint32_t>((mode >> 8u) & 0xFu, 5u));
    }
    // Write masks (a channel is written unless every bit of it is masked).
    const std::uint32_t mask = R(kMaskRgb);
    const bool keep_alpha = (R(kStencilTestEnable) & 1u) != 0 || (R(kMaskAlpha) & 0xFFu) == 0xFFu;
    p.write_mask = static_cast<std::uint8_t>(((mask & 0xFFu) != 0xFFu ? 1u : 0u) | (((mask >> 8u) & 0xFFu) != 0xFFu ? 2u : 0u) |
                                             (((mask >> 16u) & 0xFFu) != 0xFFu ? 4u : 0u) | (!keep_alpha ? 8u : 0u));
    setup_ = s;
}

void VulkanBackend::push(const gpu::Vertex &v, const gpu::Vertex *color_from) {
    const gpu::Vertex &c = color_from != nullptr ? *color_from : v;
    GpuVertex g{};
    g.x = v.x;
    g.y = v.y;
    g.z = v.z;
    g.inv_w = through_ ? 1.0f : (v.w > 0.0f ? v.w : 1.0f);
    g.u = through_ ? v.u / tex_width_ : v.u;
    g.v = through_ ? v.v / tex_height_ : v.v;
    g.color[0] = to_byte(c.r); g.color[1] = to_byte(c.g); g.color[2] = to_byte(c.b); g.color[3] = to_byte(c.a);
    g.spec[0] = to_byte(c.sr); g.spec[1] = to_byte(c.sg); g.spec[2] = to_byte(c.sb); g.spec[3] = 0;
    g.fog = v.fog;
    if (batch_.empty()) batch_layer_ = draw_layer_;
    batch_.push_back(g);
}

// HUD size and widescreen for the batch about to be drawn (hud_layout.hpp): 2D on a shown screen is placed, its scissor
// following it and its texture filtered (and clamped, when it stays inside the texture), as the OpenGL renderer does
// (emit_state); a 3D overlay is widened with a wider picture.
void VulkanBackend::place_batch(std::uint32_t &sampler, VkRect2D &scissor) {
    if (!setup_.through) {
        if (!hud_.is_shown(setup_.layout.target)) return;
        const float by = hud_.note_3d(std::span<const GpuVertex>(batch_), setup_.layout.clear, setup_.overlay, setup_.skinned);
        HudLayout::widen(std::span<GpuVertex>(batch_), by);
        return;
    }
    HudLayout::Batch2d batch = setup_.layout;
    batch.layer = batch_layer_;
    const HudLayout::Placement p = hud_.place_2d(std::span<GpuVertex>(batch_), batch, live_->hud_size.load(std::memory_order_relaxed));
    if (!p.resized()) return;
    if (setup_.textured) {
        const bool linear = resolve_texture_sampling({live_->texture_filter.load(std::memory_order_relaxed), setup_.game_linear, true, true}).linear;
        sampler = (linear ? 1u : 0u) | (p.clamp ? 2u | 4u : sampler & (2u | 4u));
    }
    if (p.keep_scissor) return;
    // The scissor's edges in PSP pixels, placed, and back at the internal resolution.
    const float scale = static_cast<float>(scale_);
    const auto x = [&](std::int64_t v) { return static_cast<std::int32_t>(std::lround(p.x(static_cast<float>(v) / scale) * scale)); };
    const auto y = [&](std::int64_t v) { return static_cast<std::int32_t>(std::lround(p.y(static_cast<float>(v) / scale) * scale)); };
    const std::int32_t left = std::max(0, x(scissor.offset.x)), top = std::max(0, y(scissor.offset.y));
    const std::int32_t right = x(std::int64_t{scissor.offset.x} + scissor.extent.width);
    const std::int32_t bottom = y(std::int64_t{scissor.offset.y} + scissor.extent.height);
    scissor = {{left, top}, {static_cast<std::uint32_t>(std::max(0, right - left)), static_cast<std::uint32_t>(std::max(0, bottom - top))}};
}

void VulkanBackend::draw_batch() {
    if (batch_.empty()) return;
    if (failed_ || setup_.target == nullptr || setup_.target != current_ || setup_.target->framebuffer == VK_NULL_HANDLE) {
        batch_.clear();
        return;
    }
    std::uint32_t sampler = setup_.sampler;
    VkRect2D scissor = setup_.scissor;
    place_batch(sampler, scissor);
    const VkDeviceSize bytes = batch_.size() * sizeof(GpuVertex);
    const Slice slice = allocate(bytes, sizeof(GpuVertex)); // a whole number of vertices from the buffer's start
    const VkPipeline pipeline = pipeline_for(setup_.pipeline);
    const VkDescriptorSet set = descriptor_for(setup_.texture, samplers_[sampler]);
    if (slice.data == nullptr || pipeline == VK_NULL_HANDLE || set == VK_NULL_HANDLE) {
        batch_.clear();
        return;
    }
    std::memcpy(slice.data, batch_.data(), bytes);
    Target &rt = *setup_.target;
    begin_pass(rt);
    VkCommandBuffer cmd = frames_[static_cast<std::size_t>(current_frame_)].main;
    const bool all = !bound_.valid;
    if (all) { // the target's size: the same for the whole pass
        const VkViewport viewport{0.0f, 0.0f, static_cast<float>(rt.color.width), static_cast<float>(rt.color.height), 0.0f, 1.0f};
        api_.vkCmdSetViewport(cmd, 0, 1, &viewport);
    }
    if (all || bound_.pipeline != pipeline) {
        api_.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
        bound_.pipeline = pipeline;
    }
    scissor.extent.width = std::min<std::uint32_t>(scissor.extent.width, rt.color.width - std::min<std::uint32_t>(rt.color.width, scissor.offset.x));
    scissor.extent.height = std::min<std::uint32_t>(scissor.extent.height, rt.color.height - std::min<std::uint32_t>(rt.color.height, scissor.offset.y));
    if (all || std::memcmp(&bound_.scissor, &scissor, sizeof scissor) != 0) {
        api_.vkCmdSetScissor(cmd, 0, 1, &scissor);
        bound_.scissor = scissor;
    }
    if (all || std::memcmp(bound_.blend_constant, setup_.blend_constant, sizeof setup_.blend_constant) != 0) {
        api_.vkCmdSetBlendConstants(cmd, setup_.blend_constant);
        std::memcpy(bound_.blend_constant, setup_.blend_constant, sizeof setup_.blend_constant);
    }
    if (all || std::memcmp(&bound_.constants, &setup_.constants, sizeof(DrawConstants)) != 0) {
        api_.vkCmdPushConstants(cmd, draw_layout_, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                                sizeof(DrawConstants), &setup_.constants);
        bound_.constants = setup_.constants;
    }
    if (all || bound_.set != set) {
        api_.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, draw_layout_, 0, 1, &set, 0, nullptr);
        bound_.set = set;
    }
    if (all || bound_.vertices != slice.buffer) { // from its start: the draws of one arena chunk share the binding
        const VkDeviceSize start = 0;
        api_.vkCmdBindVertexBuffers(cmd, 0, 1, &slice.buffer, &start);
        bound_.vertices = slice.buffer;
    }
    bound_.valid = true;
    api_.vkCmdDraw(cmd, static_cast<std::uint32_t>(batch_.size()), 1, static_cast<std::uint32_t>(slice.offset / sizeof(GpuVertex)), 0);
    batch_.clear();
    ++draws_this_frame_;
}

void VulkanBackend::flush() {
    draw_batch();
    if (failed_) return;
    // Testing aid, as MHF_GL_READBACK: MHF_VK_READBACK=1 copies drawn targets back into guest VRAM after every list, so
    // that tests that read pixels (homebrew/getest) can check this renderer too.
    static const bool readback = [] {
        const char *v = std::getenv("MHF_VK_READBACK");
        return v != nullptr && v[0] == '1';
    }();
    if (readback && !failed_) {
        read_back();
        return;
    }
    // A game that draws a lot without showing it (loading) would grow one frame's commands without end.
    const Frame &f = frames_[static_cast<std::size_t>(current_frame_)];
    if (draws_this_frame_ > 20000 || f.arena.total > (64u << 20u)) {
        have_state_ = false;
        submit(false);
    }
}

// Every target drawn in this flip, written into guest VRAM in its format, one pixel of each scale x scale block (as the
// OpenGL renderer's read back does). Waits for the GPU.
void VulkanBackend::read_back() {
    end_pass();
    struct Copy {
        Target *target;
        Slice out;
    };
    std::vector<Copy> copies;
    VkCommandBuffer cmd = frames_[static_cast<std::size_t>(current_frame_)].main;
    for (auto &[address, rt] : targets_) {
        if (rt.last_draw != frame_) continue;
        const Slice out = allocate(static_cast<VkDeviceSize>(rt.color.width) * rt.color.height * 4u, 16);
        if (out.data == nullptr) continue;
        VkBufferImageCopy copy{};
        copy.bufferOffset = out.offset;
        copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy.imageExtent = {rt.color.width, rt.color.height, 1};
        api_.vkCmdCopyImageToBuffer(cmd, rt.color.image, VK_IMAGE_LAYOUT_GENERAL, out.buffer, 1, &copy);
        copies.push_back({&rt, out});
    }
    barrier(cmd);
    have_state_ = false;
    if (copies.empty() || !submit(true)) return;
    const std::size_t s = static_cast<std::size_t>(scale_);
    for (const Copy &c : copies) {
        const Target &rt = *c.target;
        const std::uint32_t bpp = rt.bytes_per_pixel();
        for (std::uint32_t y = 0; y < rt.height; ++y) {
            std::uint8_t *row = memory_.raw_pointer(0x04000000u + rt.address + y * rt.stride * bpp, rt.width * bpp);
            if (row == nullptr) continue;
            for (std::uint32_t x = 0; x < rt.width; ++x) {
                const std::uint8_t *pixel = c.out.data + ((y * s) * rt.color.width + x * s) * 4u;
                pack_pixel(pixel, rt.format, row + x * bpp);
            }
        }
    }
}

// ---------------------------------------------------------------- transfers

void VulkanBackend::upload_rect(Target &rt, std::uint32_t x, std::uint32_t y, std::uint32_t w, std::uint32_t h) {
    w = std::min(w, rt.width > x ? rt.width - x : 0u);
    h = std::min(h, rt.height > y ? rt.height - y : 0u);
    if (w == 0 || h == 0) return;
    const std::uint32_t bpp = rt.bytes_per_pixel();
    const Slice staging = allocate(static_cast<VkDeviceSize>(w) * h * 4u, 16);
    if (staging.data == nullptr) return;
    auto *pixels = reinterpret_cast<std::uint32_t *>(staging.data);
    for (std::uint32_t row = 0; row < h; ++row) {
        const std::uint32_t address = 0x04000000u + rt.address + ((y + row) * rt.stride + x) * bpp;
        const std::uint8_t *p = memory_.raw_pointer(address, w * bpp);
        for (std::uint32_t col = 0; col < w; ++col) {
            pixels[static_cast<std::size_t>(row) * w + col] = p != nullptr ? framebuffer_pixel(p + col * bpp, rt.format) : 0u;
        }
    }
    end_pass();
    VkCommandBuffer cmd = frames_[static_cast<std::size_t>(current_frame_)].main;
    if (upload_image_.width < w || upload_image_.height < h) {
        discard_image(upload_image_);
        if (!create_image(std::max(w, 512u), std::max(h, 512u), kColorFormat,
                          VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, // it has a view
                          VK_IMAGE_ASPECT_COLOR_BIT, upload_image_)) {
            return;
        }
        initialize_layout(cmd, upload_image_.image, VK_IMAGE_ASPECT_COLOR_BIT);
    }
    VkBufferImageCopy copy{};
    copy.bufferOffset = staging.offset;
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.imageExtent = {w, h, 1};
    api_.vkCmdCopyBufferToImage(cmd, staging.buffer, upload_image_.image, VK_IMAGE_LAYOUT_GENERAL, 1, &copy);
    barrier(cmd);
    const std::int32_t s = scale_;
    VkImageBlit blit{};
    blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    blit.dstSubresource = blit.srcSubresource;
    blit.srcOffsets[1] = {static_cast<std::int32_t>(w), static_cast<std::int32_t>(h), 1};
    blit.dstOffsets[0] = {static_cast<std::int32_t>(x) * s, static_cast<std::int32_t>(y) * s, 0};
    blit.dstOffsets[1] = {static_cast<std::int32_t>(x + w) * s, static_cast<std::int32_t>(y + h) * s, 1};
    api_.vkCmdBlitImage(cmd, upload_image_.image, VK_IMAGE_LAYOUT_GENERAL, rt.color.image, VK_IMAGE_LAYOUT_GENERAL, 1, &blit,
                        VK_FILTER_NEAREST);
    barrier(cmd);
}

// A rectangle of a render target written into guest RAM at the PSP's resolution, in the target's format: each PSP pixel is
// the average of the scale x scale pixels drawn for it. Waits for the GPU.
void VulkanBackend::copy_to_ram(Target &from, std::uint32_t src, std::uint32_t sx, std::uint32_t sy, std::uint32_t dst,
                                std::uint32_t dst_stride, std::uint32_t dx, std::uint32_t dy, std::uint32_t width,
                                std::uint32_t height) {
    const std::uint32_t bpp = from.bytes_per_pixel();
    const std::uint32_t src_offset = ((src & 0x001FFFFFu) - from.address) / bpp;
    const std::uint32_t fx = src_offset % from.stride + sx, fy = src_offset / from.stride + sy;
    if (fx >= from.width || fy >= from.height) return;
    width = std::min(width, from.width - fx);
    height = std::min(height, from.height - fy);
    const std::uint32_t s = static_cast<std::uint32_t>(scale_);
    const std::uint32_t w = width * s, h = height * s;
    const Slice out = allocate(static_cast<VkDeviceSize>(w) * h * 4u, 16);
    if (out.data == nullptr) return;
    end_pass();
    VkCommandBuffer cmd = frames_[static_cast<std::size_t>(current_frame_)].main;
    VkBufferImageCopy copy{};
    copy.bufferOffset = out.offset;
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.imageOffset = {static_cast<std::int32_t>(fx * s), static_cast<std::int32_t>(fy * s), 0};
    copy.imageExtent = {w, h, 1};
    api_.vkCmdCopyImageToBuffer(cmd, from.color.image, VK_IMAGE_LAYOUT_GENERAL, out.buffer, 1, &copy);
    barrier(cmd);
    have_state_ = false;
    if (!submit(true)) return;
    const std::uint8_t *rgba = out.data; // its frame is done, and its arena is not reused before the ring comes round
    const std::uint32_t samples = s * s;
    for (std::uint32_t y = 0; y < height; ++y) {
        std::uint8_t *row = memory_.raw_pointer(dst + ((dy + y) * dst_stride + dx) * bpp, width * bpp);
        if (row == nullptr) continue;
        for (std::uint32_t x = 0; x < width; ++x) {
            std::uint32_t sum[4]{};
            for (std::uint32_t j = 0; j < s; ++j) {
                const std::uint8_t *p = rgba + ((static_cast<std::size_t>(y) * s + j) * w + static_cast<std::size_t>(x) * s) * 4u;
                for (std::uint32_t i = 0; i < s; ++i, p += 4) {
                    for (int ch = 0; ch < 4; ++ch) sum[ch] += p[ch];
                }
            }
            const std::uint8_t pixel[4] = {static_cast<std::uint8_t>(sum[0] / samples), static_cast<std::uint8_t>(sum[1] / samples),
                                           static_cast<std::uint8_t>(sum[2] / samples), static_cast<std::uint8_t>(sum[3] / samples)};
            pack_pixel(pixel, from.format, row + x * bpp);
        }
    }
}

void VulkanBackend::block_transfer(std::uint32_t src, std::uint32_t, std::uint32_t sx, std::uint32_t sy, std::uint32_t dst,
                                   std::uint32_t dst_stride, std::uint32_t dx, std::uint32_t dy, std::uint32_t width,
                                   std::uint32_t height, std::uint32_t bpp) {
    if (failed_) return;
    draw_batch();
    have_state_ = false;
    const bool src_vram = (src & 0x0F000000u) == 0x04000000u, dst_vram = (dst & 0x0F000000u) == 0x04000000u;
    Target *from = src_vram ? find_target(src & 0x001FFFFFu, true) : nullptr;
    if (!dst_vram) {
        // Into RAM: the GE already copied the bytes, but out of a framebuffer it has drawn they are stale, since the
        // picture only lives in the render target (the quest-end screen keeps a copy of the last hunting picture so).
        if (from != nullptr && from->bytes_per_pixel() == bpp) copy_to_ram(*from, src, sx, sy, dst, dst_stride, dx, dy, width, height);
        return;
    }
    // A framebuffer already there keeps its format (565, 5551 or 4444 all copy 2 bytes a pixel): target_for would
    // otherwise make it again as 5551 and lose what was drawn in it.
    std::uint32_t format = bpp == 4 ? 3u : 1u;
    if (const auto there = targets_.find(dst & 0x001FFFF0u); there != targets_.end() && there->second.bytes_per_pixel() == bpp) {
        format = there->second.format;
    }
    if (from != nullptr && from->bytes_per_pixel() == bpp) {
        // Framebuffer to framebuffer (or to a texture area): copy on the GPU at full resolution.
        const std::uint32_t src_offset = ((src & 0x001FFFFFu) - from->address) / bpp;
        const std::uint32_t fx = src_offset % from->stride + sx, fy = src_offset / from->stride + sy;
        const std::uint32_t from_address = from->address;
        Target &to = target_for(dst & 0x001FFFF0u, dst_stride, format, dy + height);
        if (failed_ || to.color.image == VK_NULL_HANDLE) return; // it could not be made
        from = find_target(from_address, true); // target_for may have made room by dropping targets
        if (from == nullptr) return;
        to.last_draw = frame_;
        end_pass();
        VkImage source = from->color.image;
        if (from == &to) {
            const Image *copy = copy_of(*from); // overlapping copies are undefined: copy the source out first
            if (copy == nullptr) return;
            source = copy->image;
        }
        const std::int32_t s = scale_;
        VkImageBlit blit{};
        blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        blit.dstSubresource = blit.srcSubresource;
        // Only what both of them hold: cut on one side alone, the blit would stretch the picture.
        if (fx >= from->width || fy >= from->height || dx >= to.width || dy >= to.height) return;
        const std::uint32_t w = std::min({width, from->width - fx, to.width - dx});
        const std::uint32_t h = std::min({height, from->height - fy, to.height - dy});
        if (w == 0 || h == 0) return;
        const auto corner = [s](std::uint32_t x, std::uint32_t y, std::int32_t z) {
            return VkOffset3D{static_cast<std::int32_t>(x) * s, static_cast<std::int32_t>(y) * s, z};
        };
        blit.srcOffsets[0] = corner(fx, fy, 0);
        blit.srcOffsets[1] = corner(fx + w, fy + h, 1);
        blit.dstOffsets[0] = corner(dx, dy, 0);
        blit.dstOffsets[1] = corner(dx + w, dy + h, 1);
        VkCommandBuffer cmd = frames_[static_cast<std::size_t>(current_frame_)].main;
        api_.vkCmdBlitImage(cmd, source, VK_IMAGE_LAYOUT_GENERAL, to.color.image, VK_IMAGE_LAYOUT_GENERAL, 1, &blit,
                            VK_FILTER_NEAREST);
        barrier(cmd);
        return;
    }
    // CPU-made pixels copied into a framebuffer the GE draws to: bring them into the render target.
    if (Target *to = find_target(dst & 0x001FFFFFu, true)) {
        const std::uint32_t offset = ((dst & 0x001FFFFFu) - to->address) / to->bytes_per_pixel();
        upload_rect(*to, offset % to->stride + dx, offset / to->stride + dy, width, height);
    }
}

// ---------------------------------------------------------------- presentation

void VulkanBackend::present(std::uint32_t address, std::uint32_t stride, std::uint32_t pixel_format) {
    if (failed_) {
        if (!failed_logged_) std::fprintf(stderr, "[vulkan] the renderer stopped after an error: nothing more is shown\n");
        failed_logged_ = true;
        batch_.clear();
        return;
    }
    draw_batch();
    end_pass();
    have_state_ = false;
    apply_live_scale();
    const std::uint32_t offset = address & 0x001FFFFFu;
    const Image *picture = nullptr;
    float uv_max[2] = {1, 1};
    Target *drawn = nullptr;
    VkCommandBuffer cmd = frames_[static_cast<std::size_t>(current_frame_)].main;
    const auto it = targets_.find(offset);
    // A target the GE drew since the last flip (or the one before) shows what the game rendered; otherwise the CPU
    // made this screen (movies, loading screens), so show guest memory.
    last_picture_.target = false;
    last_picture_.address = offset;
    blur_ready_ = false;
    if (it != targets_.end() && it->second.last_draw + 1 >= frame_) {
        last_picture_.target = true;
        drawn = &it->second;
        hud_.shown(offset); // the HUD is sized on the screens the game shows (two or three, in turn)
        picture = &drawn->color;
        uv_max[0] = 480.0f / static_cast<float>(drawn->width);
        uv_max[1] = 272.0f / static_cast<float>(drawn->height);
    } else {
        const std::uint32_t bpp = pixel_format == 3 ? 4u : 2u;
        const std::uint32_t minimum_stride =
            (address & 0x0F000000u) == 0x04000000u || (address & 0x0F000000u) == 0x08000000u ? 480u : 512u;
        stride = std::max(stride, minimum_stride);
        const std::size_t needed = static_cast<std::size_t>(stride) * 271u * bpp + 480u * bpp;
        const Slice staging = memory_.contains(address, needed) ? allocate(480u * 272u * 4u, 16) : Slice{};
        if (staging.data != nullptr) {
            const std::uint8_t *base = memory_.raw_pointer(address, needed);
            auto *pixels = reinterpret_cast<std::uint32_t *>(staging.data);
            for (std::uint32_t y = 0; y < 272; ++y) {
                for (std::uint32_t x = 0; x < 480; ++x) pixels[y * 480u + x] = framebuffer_pixel(base + (y * stride + x) * bpp, pixel_format);
            }
            if (display_image_.image == VK_NULL_HANDLE &&
                create_image(480, 272, kColorFormat,
                             VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                             VK_IMAGE_ASPECT_COLOR_BIT, display_image_)) {
                initialize_layout(cmd, display_image_.image, VK_IMAGE_ASPECT_COLOR_BIT);
            }
            if (display_image_.image != VK_NULL_HANDLE) {
                barrier(cmd); // the last picture shown from it is done
                VkBufferImageCopy copy{};
                copy.bufferOffset = staging.offset;
                copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
                copy.imageExtent = {480, 272, 1};
                api_.vkCmdCopyBufferToImage(cmd, staging.buffer, display_image_.image, VK_IMAGE_LAYOUT_GENERAL, 1, &copy);
                barrier(cmd);
                picture = &display_image_;
            }
        }
    }
    // A picture whose 3D no 2D followed has not had its SMAA yet.
    if (drawn != nullptr && live_->smaa.load(std::memory_order_relaxed) && smaa_scene_frame_ == frame_ &&
        smaa_done_frame_ != frame_ && smaa_scene_address_ == drawn->address && screen_sized(*drawn)) {
        smaa_done_frame_ = frame_;
        apply_smaa(*drawn);
    }
    if (picture != nullptr) {
        dump(*picture, static_cast<std::uint32_t>(std::lround(uv_max[0] * static_cast<float>(picture->width))),
             static_cast<std::uint32_t>(std::lround(uv_max[1] * static_cast<float>(picture->height))));
    }
    copy_shown_to_vram(drawn);
    ++pacing_totals_[PacingEvent::Disabled]; // no interpolation yet
    // Widescreen: a picture with 3D in it is stretched to the window's shape; the rest keeps the PSP's.
    last_picture_.aspect = hud_.picture_aspect(drawn != nullptr);
    show(picture, uv_max[0], uv_max[1], last_picture_.aspect);
    finish_flip();
}

// Some games read the picture on screen with the CPU (Freedom Unite's quest rewards use the last hunting picture). The
// picture shown is copied back into its framebuffer at 480x272, read once the GPU is done with it, so drawing never
// waits; each framebuffer every fourth flip at most (as the OpenGL renderer does).
void VulkanBackend::copy_shown_to_vram(Target *shown) {
    constexpr std::uint32_t kWidth = 480, kHeight = 272;
    if (pending_readback_.active) {
        bool done = false;
        for (const Frame &f : frames_) {
            if (f.serial == pending_readback_.serial) done = !f.submitted || api_.vkGetFenceStatus(dev_, f.fence) == VK_SUCCESS;
        }
        if (serial_ > pending_readback_.serial + kFrames) done = true; // its frame has been reused: long done
        if (!done) return;
        const PendingReadback p = pending_readback_;
        pending_readback_.active = false;
        const std::uint8_t *rgba = readback_buffer_.mapped;
        const std::uint32_t bpp = p.format == 3 ? 4u : 2u;
        for (std::uint32_t y = 0; y < p.height; ++y) {
            std::uint8_t *row = memory_.raw_pointer(0x04000000u + p.address + y * p.stride * bpp, p.width * bpp);
            if (row == nullptr) continue;
            const std::uint8_t *line = rgba + static_cast<std::size_t>(y) * p.width * 4u;
            if (p.format == 3) {
                std::memcpy(row, line, p.width * 4u);
                continue;
            }
            for (std::uint32_t x = 0; x < p.width; ++x) pack_pixel(line + x * 4u, p.format, row + x * bpp);
        }
    }
    if (shown == nullptr || (shown->copied != 0 && frame_ + 1 - shown->copied < 4)) return;
    shown->copied = frame_ + 1;
    const std::uint32_t width = std::min(kWidth, shown->width), height = std::min(kHeight, shown->height);
    const std::int32_t s = scale_;
    VkCommandBuffer cmd = frames_[static_cast<std::size_t>(current_frame_)].main;
    VkImageBlit blit{};
    blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    blit.dstSubresource = blit.srcSubresource;
    blit.srcOffsets[1] = {static_cast<std::int32_t>(width) * s, static_cast<std::int32_t>(height) * s, 1};
    blit.dstOffsets[1] = {static_cast<std::int32_t>(width), static_cast<std::int32_t>(height), 1};
    api_.vkCmdBlitImage(cmd, shown->color.image, VK_IMAGE_LAYOUT_GENERAL, readback_image_.image, VK_IMAGE_LAYOUT_GENERAL, 1,
                        &blit, VK_FILTER_LINEAR);
    barrier(cmd);
    VkBufferImageCopy copy{};
    copy.bufferRowLength = width;
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.imageExtent = {width, height, 1};
    api_.vkCmdCopyImageToBuffer(cmd, readback_image_.image, VK_IMAGE_LAYOUT_GENERAL, readback_buffer_.buffer, 1, &copy);
    barrier(cmd);
    pending_readback_ = {true, serial_ + 1, shown->address, shown->stride, shown->format, width, height};
}

// Debugging: MHF_VK_DUMP=<folder> writes every MHF_VK_DUMP_EVERY-th picture shown (default 60) as vk_<n>.ppm, at the
// internal resolution. Waits for the GPU.
void VulkanBackend::dump(const Image &picture, std::uint32_t w, std::uint32_t h) {
    static const char *folder = std::getenv("MHF_VK_DUMP");
    static const unsigned long every = [] {
        const char *v = std::getenv("MHF_VK_DUMP_EVERY");
        return v != nullptr ? std::max(1ul, std::strtoul(v, nullptr, 10)) : 60ul;
    }();
    if (folder == nullptr || (shown_ + 1) % every != 0) return;
    w = std::min(w, picture.width);
    h = std::min(h, picture.height);
    const Slice out = allocate(static_cast<VkDeviceSize>(w) * h * 4u, 16);
    if (out.data == nullptr) return;
    VkCommandBuffer cmd = frames_[static_cast<std::size_t>(current_frame_)].main;
    VkBufferImageCopy copy{};
    copy.bufferOffset = out.offset;
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.imageExtent = {w, h, 1};
    api_.vkCmdCopyImageToBuffer(cmd, picture.image, VK_IMAGE_LAYOUT_GENERAL, out.buffer, 1, &copy);
    barrier(cmd);
    if (!submit(true)) return;
    char path[1024];
    std::snprintf(path, sizeof path, "%s/vk_%06llu.ppm", folder, static_cast<unsigned long long>(shown_ + 1));
    if (std::FILE *f = std::fopen(path, "wb")) {
        std::fprintf(f, "P6\n%u %u\n255\n", w, h);
        std::vector<std::uint8_t> rgb(static_cast<std::size_t>(w) * 3u);
        for (std::uint32_t y = 0; y < h; ++y) {
            const std::uint8_t *line = out.data + static_cast<std::size_t>(y) * w * 4u;
            for (std::uint32_t x = 0; x < w; ++x) std::memcpy(&rgb[x * 3u], line + x * 4u, 3);
            std::fwrite(rgb.data(), 1, rgb.size(), f);
        }
        std::fclose(f);
    }
}

// Called by the GE worker while the menu is up and no picture came (next_wakeup): the last picture again, with the menu
// over it.
void VulkanBackend::tick() {
    if (failed_) return;
    draw_batch();
    end_pass();
    have_state_ = false;
    const Image *picture = nullptr;
    float uv_max[2] = {1, 1};
    if (last_picture_.target) {
        if (const auto it = targets_.find(last_picture_.address); it != targets_.end() && it->second.color.image != VK_NULL_HANDLE) {
            picture = &it->second.color;
            uv_max[0] = 480.0f / static_cast<float>(it->second.width);
            uv_max[1] = 272.0f / static_cast<float>(it->second.height);
        }
    } else if (display_image_.image != VK_NULL_HANDLE) {
        picture = &display_image_;
    }
    redraw_only_ = true;
    show(picture, uv_max[0], uv_max[1], last_picture_.aspect);
    redraw_only_ = false;
}

// Puts a picture in the window (vk::Presenter): letterboxed to `aspect` (the PSP's 480:272, or wider for a 3D picture with
// widescreen on), with the overlay (system dialogs, the menu) on top, at a shape of its own.
void VulkanBackend::show(const Image *picture, float uv_max_x, float uv_max_y, float aspect) {
    ++shown_;
    last_show_ = Clock::now();
    const double before_swap_us = std::exchange(cost_, Cost{}).sum();
    Frame &f = frames_[static_cast<std::size_t>(current_frame_)];
    std::uint32_t index = 0;
    const bool acquired = presenter_ != nullptr && presenter_->acquire(f.acquired, index);
    cost_.image_wait_us = microseconds_since(last_show_);
    if (!acquired) {
        submit(false); // off screen, or the window is minimized, say: draw on, show nothing
        count_picture(false, before_swap_us);
        return;
    }
    // Overlay: uploaded when it changed.
    if (overlay_ != nullptr) {
        std::lock_guard lock(overlay_->mutex);
        if (overlay_->generation != overlay_generation_) {
            overlay_generation_ = overlay_->generation;
            if (overlay_->visible && !overlay_visible_) overlay_shown_at_ = Clock::now();
            overlay_visible_ = overlay_->visible && overlay_->width > 0;
            if (overlay_visible_) {
                const std::uint32_t w = static_cast<std::uint32_t>(overlay_->width), h = static_cast<std::uint32_t>(overlay_->height);
                const Slice staging = allocate(static_cast<VkDeviceSize>(w) * h * 4u, 16);
                if (overlay_image_.width != w || overlay_image_.height != h) {
                    discard_image(overlay_image_);
                    if (create_image(w, h, kColorFormat, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                                     VK_IMAGE_ASPECT_COLOR_BIT, overlay_image_)) {
                        initialize_layout(f.main, overlay_image_.image, VK_IMAGE_ASPECT_COLOR_BIT);
                    }
                }
                if (staging.data != nullptr && overlay_image_.image != VK_NULL_HANDLE) {
                    std::memcpy(staging.data, overlay_->pixels.data(), static_cast<std::size_t>(w) * h * 4u);
                    barrier(f.main);
                    VkBufferImageCopy copy{};
                    copy.bufferOffset = staging.offset;
                    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
                    copy.imageExtent = {w, h, 1};
                    api_.vkCmdCopyBufferToImage(f.main, staging.buffer, overlay_image_.image, VK_IMAGE_LAYOUT_GENERAL, 1, &copy);
                    barrier(f.main);
                } else {
                    overlay_visible_ = false;
                }
            }
        }
    }
    bool menu = false;
    if (overlay_ != nullptr) {
        std::lock_guard lock(overlay_->mutex);
        menu = overlay_->continuous;
    }
    vk::Presenter::Layer layers[2];
    std::size_t count = 0;
    if (picture != nullptr) {
        vk::Presenter::Layer &layer = layers[count++];
        const VkExtent2D window = c_->swapchain_extent;
        // The menu is open: the whole window shows the game running behind it, blurred and darkened (cropped to its shape).
        const Image *blurred = menu ? blur(*picture, uv_max_x, uv_max_y, aspect, window) : nullptr;
        if (blurred != nullptr) {
            layer.set = descriptor_for(blurred->view, samplers_[1 | 2 | 4]);
            layer.aspect = static_cast<float>(window.width) / static_cast<float>(window.height);
        } else {
            layer.set = descriptor_for(picture->view, samplers_[1 | 2 | 4]);
            layer.uv_max[0] = uv_max_x;
            layer.uv_max[1] = uv_max_y;
            layer.aspect = aspect;
        }
    }
    if (overlay_visible_) {
        vk::Presenter::Layer &layer = layers[count++];
        layer.set = descriptor_for(overlay_image_.view, samplers_[1 | 2 | 4]);
        {
            std::lock_guard lock(overlay_->mutex);
            if (overlay_->aspect > 0.0f) layer.aspect = overlay_->aspect;
        }
        const float t = std::chrono::duration<float>(Clock::now() - overlay_shown_at_).count() / 0.15f;
        const float a = std::clamp(t, 0.0f, 1.0f);
        layer.alpha = a * (2.0f - a); // ease out
    }
    presenter_->record(f.main, index, layers, count);
    submit(false, true, index);
    count_picture(!failed_, before_swap_us);
}

// For the frame pacing measurement, as the OpenGL renderer counts its swaps: a picture counts once it was handed to the
// window, and not while the menu is up. "swap" is all that can wait there, which OpenGL does in one call.
void VulkanBackend::count_picture(bool handed_over, double before_swap_us) {
    const Cost swap = std::exchange(cost_, Cost{});
    if (redraw_only_ || !live_->frame_pacing.active()) return;
    if (overlay_ != nullptr) {
        std::lock_guard lock(overlay_->mutex);
        if (overlay_->continuous) return;
    }
    if (!handed_over) {
        ++pacing_totals_[PacingEvent::NonInterpolatedSwapFailed];
        return;
    }
    const auto now = Clock::now();
    pacing_totals_.swap_us += swap.sum();
    pacing_totals_.show_us += std::chrono::duration<double, std::micro>(now - last_show_).count();
    pacing_totals_.image_wait_us += swap.image_wait_us;
    pacing_totals_.submit_us += swap.submit_us;
    pacing_totals_.present_us += swap.present_us;
    pacing_totals_.gpu_wait_us += swap.gpu_wait_us;
    pacing_totals_.before_swap_us += before_swap_us;
    pacing_totals_.game_cpu_us = static_cast<double>(game_thread_cpu_us().load(std::memory_order_relaxed));
    pacing_totals_.drawing_cpu_us = static_cast<double>(host_thread_cpu_us());
    live_->frame_pacing.presented(now, false, pacing_totals_);
}

void VulkanBackend::finish_flip() {
    live_->quest_hud.store(hud_.finish_flip(frame_), std::memory_order_relaxed); // what is shown over it waits for this
    ++frame_;
    hud_.set_wide_aspect(live_->wide_aspect.load(std::memory_order_relaxed)); // the next flip's (the window or the setting may have changed)
    save_pipeline_cache(false);
    // Textures unused for 600 flips are dropped, every 256 flips.
    if ((frame_ & 255u) == 0) {
        for (auto i = textures_.begin(); i != textures_.end();) {
            if (frame_ - i->second.last_use > 600) {
                discard_image(i->second.image);
                i = textures_.erase(i);
            } else {
                ++i;
            }
        }
    }
}

// The player changed the internal resolution, or there was no room for a target at the one in use: the targets are made
// again at the new one with the picture they hold, which a screen that draws only what changed still needs. A higher one
// there is no memory for is not taken; a lower one always is.
void VulkanBackend::apply_live_scale() {
    int wanted = live_->scale.exchange(0, std::memory_order_relaxed);
    if (wanted <= 0 && !unusable_addresses_.empty() && scale_ > 1) wanted = scale_ / 2;
    wanted = std::min(wanted, 10);
    if (wanted <= 0 || wanted == scale_) return;
    const int before = std::exchange(scale_, wanted);
    std::map<std::uint32_t, Target> made;
    bool fits = true;
    for (const auto &[address, rt] : targets_) {
        Target t = rt;
        t.color = t.depth = {};
        t.framebuffer = VK_NULL_HANDLE;
        t.cannot_grow = false;
        if (!(fits = allocate_target(t, rt.height))) break;
        made.emplace(address, t);
    }
    if (!fits) {
        for (auto &[address, t] : made) destroy_target(t);
        made.clear();
        if (wanted > before) {
            std::fprintf(stderr, "[vulkan] no memory for internal resolution x%d: it stays x%d\n", wanted, before);
            scale_ = before;
            return;
        }
    }
    VkCommandBuffer cmd = frames_[static_cast<std::size_t>(current_frame_)].main;
    for (auto &[address, t] : made) {
        const Image &old = targets_.at(address).color;
        VkImageBlit blit{};
        blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        blit.dstSubresource = blit.srcSubresource;
        blit.srcOffsets[1] = {static_cast<std::int32_t>(old.width), static_cast<std::int32_t>(old.height), 1};
        blit.dstOffsets[1] = {static_cast<std::int32_t>(t.color.width), static_cast<std::int32_t>(t.color.height), 1};
        api_.vkCmdBlitImage(cmd, old.image, VK_IMAGE_LAYOUT_GENERAL, t.color.image, VK_IMAGE_LAYOUT_GENERAL, 1, &blit, VK_FILTER_LINEAR);
    }
    if (!made.empty()) barrier(cmd);
    current_ = nullptr;
    setup_.target = nullptr;
    for (auto &[address, rt] : targets_) destroy_target(rt);
    targets_ = std::move(made);
    unusable_addresses_.clear();
    drop_smaa_targets();
    if (smaa_ready_) smaa_failed_ = false; // only its images were missing: they may fit at the new size
    std::fprintf(stderr, "[vulkan] internal resolution x%d\n", scale_);
    for (int i = 0; !fits && i < kFrames; ++i) { // the old ones' memory is needed now
        if (!submit(true)) return;
    }
}

// ---------------------------------------------------------------- post-processing: SMAA and the menu's blur

VkShaderModule VulkanBackend::shader_module(const std::uint32_t *code, std::size_t bytes) {
    auto info = vk::make<VkShaderModuleCreateInfo>(VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO);
    info.codeSize = bytes;
    info.pCode = code;
    VkShaderModule m{};
    if (!vk::check(api_.vkCreateShaderModule(dev_, &info, nullptr, &m), "vkCreateShaderModule")) return VK_NULL_HANDLE;
    post_modules_.push_back(m);
    return m;
}

// The render pass and the pipeline layout both effects draw with.
bool VulkanBackend::ensure_post() {
    if (post_pass_ != VK_NULL_HANDLE && post_layout_ != VK_NULL_HANDLE) return true;
    if (post_pass_ == VK_NULL_HANDLE) {
        // One color image, cleared (SMAA's passes discard where there is nothing to write), kept in GENERAL as every image here.
        VkAttachmentDescription attachment{};
        attachment.format = kColorFormat;
        attachment.samples = VK_SAMPLE_COUNT_1_BIT;
        attachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        attachment.initialLayout = attachment.finalLayout = VK_IMAGE_LAYOUT_GENERAL;
        VkAttachmentReference color_ref{0, VK_IMAGE_LAYOUT_GENERAL};
        VkSubpassDescription subpass{};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.colorAttachmentCount = 1;
        subpass.pColorAttachments = &color_ref;
        auto pass = vk::make<VkRenderPassCreateInfo>(VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO);
        pass.attachmentCount = 1;
        pass.pAttachments = &attachment;
        pass.subpassCount = 1;
        pass.pSubpasses = &subpass;
        if (!vk::check(api_.vkCreateRenderPass(dev_, &pass, nullptr, &post_pass_), "vkCreateRenderPass (post)")) return false;
    }
    const VkDescriptorSetLayout sets[3] = {set_layout_, set_layout_, set_layout_};
    VkPushConstantRange range{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(PostConstants)};
    auto info = vk::make<VkPipelineLayoutCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO);
    info.setLayoutCount = 3;
    info.pSetLayouts = sets;
    info.pushConstantRangeCount = 1;
    info.pPushConstantRanges = &range;
    return vk::check(api_.vkCreatePipelineLayout(dev_, &info, nullptr, &post_layout_), "vkCreatePipelineLayout (post)");
}

// A rectangle over the viewport (four vertices, no vertex buffer), nothing blended or tested. `pass` is post_pass_ or
// target_pass_ (SMAA's last pass draws into the render target itself).
VkPipeline VulkanBackend::make_post_pipeline(VkShaderModule vs, VkShaderModule fs, VkRenderPass pass) {
    if (vs == VK_NULL_HANDLE || fs == VK_NULL_HANDLE) return VK_NULL_HANDLE;
    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, vs, "main", nullptr};
    stages[1] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fs, "main", nullptr};
    auto input = vk::make<VkPipelineVertexInputStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO);
    auto assembly = vk::make<VkPipelineInputAssemblyStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO);
    assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
    auto viewport = vk::make<VkPipelineViewportStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO);
    viewport.viewportCount = 1;
    viewport.scissorCount = 1;
    auto raster = vk::make<VkPipelineRasterizationStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO);
    raster.polygonMode = VK_POLYGON_MODE_FILL;
    raster.cullMode = VK_CULL_MODE_NONE;
    raster.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    raster.lineWidth = 1.0f;
    auto multisample = vk::make<VkPipelineMultisampleStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO);
    multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    auto depth = vk::make<VkPipelineDepthStencilStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO);
    depth.depthCompareOp = VK_COMPARE_OP_ALWAYS;
    VkPipelineColorBlendAttachmentState blend{};
    blend.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    auto blending = vk::make<VkPipelineColorBlendStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO);
    blending.attachmentCount = 1;
    blending.pAttachments = &blend;
    const VkDynamicState dynamic_states[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    auto dynamic = vk::make<VkPipelineDynamicStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO);
    dynamic.dynamicStateCount = 2;
    dynamic.pDynamicStates = dynamic_states;
    auto info = vk::make<VkGraphicsPipelineCreateInfo>(VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO);
    info.stageCount = 2;
    info.pStages = stages;
    info.pVertexInputState = &input;
    info.pInputAssemblyState = &assembly;
    info.pViewportState = &viewport;
    info.pRasterizationState = &raster;
    info.pMultisampleState = &multisample;
    info.pDepthStencilState = &depth;
    info.pColorBlendState = &blending;
    info.pDynamicState = &dynamic;
    info.layout = post_layout_;
    info.renderPass = pass;
    VkPipeline p{};
    if (!vk::check(api_.vkCreateGraphicsPipelines(dev_, cache_, 1, &info, nullptr, &p), "vkCreateGraphicsPipelines (post)")) {
        return VK_NULL_HANDLE;
    }
    cache_dirty_ = true;
    return p;
}

bool VulkanBackend::make_post_framebuffer(const Image &image, VkFramebuffer &out) {
    auto fb = vk::make<VkFramebufferCreateInfo>(VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO);
    fb.renderPass = post_pass_;
    fb.attachmentCount = 1;
    fb.pAttachments = &image.view;
    fb.width = image.width;
    fb.height = image.height;
    fb.layers = 1;
    return vk::check(api_.vkCreateFramebuffer(dev_, &fb, nullptr, &out), "vkCreateFramebuffer (post)");
}

// Destroyed once the GPU is done with this frame.
void VulkanBackend::drop_framebuffer(VkFramebuffer &fb) {
    if (fb == VK_NULL_HANDLE) return;
    const VkFramebuffer gone = fb;
    fb = VK_NULL_HANDLE;
    frames_[static_cast<std::size_t>(current_frame_)].garbage.push_back([this, gone] { api_.vkDestroyFramebuffer(dev_, gone, nullptr); });
}

// One pass of an effect: `area` of `framebuffer` drawn over with `pipeline`, reading `sets`. Begins and ends its own
// render pass, and leaves what it drew ready to be read. No pass of the game's may be open (end_pass): what is bound here
// replaces what bound_ remembers, which the game's next pass forgets when it begins (begin_pass).
void VulkanBackend::post_draw(VkRenderPass pass, VkFramebuffer framebuffer, VkExtent2D area, VkPipeline pipeline,
                              const VkDescriptorSet *sets, std::uint32_t count, const PostConstants &constants) {
    VkCommandBuffer cmd = frames_[static_cast<std::size_t>(current_frame_)].main;
    const VkClearValue clear{};
    auto info = vk::make<VkRenderPassBeginInfo>(VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO);
    info.renderPass = pass;
    info.framebuffer = framebuffer;
    info.renderArea = {{0, 0}, area};
    info.clearValueCount = pass == post_pass_ ? 1u : 0u; // target_pass_ loads what is there
    info.pClearValues = &clear;
    api_.vkCmdBeginRenderPass(cmd, &info, VK_SUBPASS_CONTENTS_INLINE);
    api_.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    const VkViewport viewport{0.0f, 0.0f, static_cast<float>(area.width), static_cast<float>(area.height), 0.0f, 1.0f};
    api_.vkCmdSetViewport(cmd, 0, 1, &viewport);
    const VkRect2D scissor{{0, 0}, area};
    api_.vkCmdSetScissor(cmd, 0, 1, &scissor);
    api_.vkCmdPushConstants(cmd, post_layout_, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof constants, &constants);
    api_.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, post_layout_, 0, count, sets, 0, nullptr);
    api_.vkCmdDraw(cmd, 4, 1, 0, 0);
    api_.vkCmdEndRenderPass(cmd);
    barrier(cmd);
}

void VulkanBackend::drop_smaa_targets() {
    drop_framebuffer(smaa_edges_fb_);
    drop_framebuffer(smaa_weights_fb_);
    discard_image(smaa_color_);
    discard_image(smaa_edges_);
    discard_image(smaa_weights_);
}

// SMAA's pipelines and look-up textures (once), and its images at `w` x `h`. False, and SMAA off (logged), when something
// cannot be made: the pictures are shown without it. Images that did not fit are tried again at another internal resolution.
bool VulkanBackend::ensure_smaa(std::uint32_t w, std::uint32_t h) {
    if (smaa_failed_) return false;
    const auto fail = [&](const char *what) {
        std::fprintf(stderr, "[vulkan] SMAA: %s; SMAA off\n", what);
        drop_smaa_targets();
        smaa_failed_ = true;
        return false;
    };
    VkCommandBuffer cmd = frames_[static_cast<std::size_t>(current_frame_)].main;
    if (!smaa_ready_) {
        if (!ensure_post()) return fail("no render pass");
        smaa_edge_ = make_post_pipeline(shader_module(vk::kSmaaEdgeVertSpirv, sizeof vk::kSmaaEdgeVertSpirv),
                                        shader_module(vk::kSmaaEdgeFragSpirv, sizeof vk::kSmaaEdgeFragSpirv), post_pass_);
        smaa_weight_ = make_post_pipeline(shader_module(vk::kSmaaWeightVertSpirv, sizeof vk::kSmaaWeightVertSpirv),
                                          shader_module(vk::kSmaaWeightFragSpirv, sizeof vk::kSmaaWeightFragSpirv), post_pass_);
        smaa_blend_ = make_post_pipeline(shader_module(vk::kSmaaBlendVertSpirv, sizeof vk::kSmaaBlendVertSpirv),
                                         shader_module(vk::kSmaaBlendFragSpirv, sizeof vk::kSmaaBlendFragSpirv), target_pass_);
        if (smaa_edge_ == VK_NULL_HANDLE || smaa_weight_ == VK_NULL_HANDLE || smaa_blend_ == VK_NULL_HANDLE) return fail("no pipelines");
        // The look-up textures (third_party/smaa), row 0 at the top as they are stored.
        const auto upload = [&](const smaa::LutView &lut, VkFormat format, Image &out) {
            const VkDeviceSize bytes = lut.size;
            const Slice staging = allocate(bytes, 16);
            if (staging.data == nullptr ||
                !create_image(static_cast<std::uint32_t>(lut.width), static_cast<std::uint32_t>(lut.height), format,
                              VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_IMAGE_ASPECT_COLOR_BIT, out)) {
                return false;
            }
            std::memcpy(staging.data, lut.data, lut.size);
            initialize_layout(cmd, out.image, VK_IMAGE_ASPECT_COLOR_BIT);
            VkBufferImageCopy copy{};
            copy.bufferOffset = staging.offset;
            copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            copy.imageExtent = {out.width, out.height, 1};
            api_.vkCmdCopyBufferToImage(cmd, staging.buffer, out.image, VK_IMAGE_LAYOUT_GENERAL, 1, &copy);
            return true;
        };
        if (!upload(smaa::area_tex(), VK_FORMAT_R8G8_UNORM, smaa_area_) || !upload(smaa::search_tex(), VK_FORMAT_R8_UNORM, smaa_search_)) {
            return fail("no look-up textures");
        }
        barrier(cmd);
        smaa_ready_ = true;
    }
    if (smaa_color_.image != VK_NULL_HANDLE && smaa_color_.width == w && smaa_color_.height == h) return true;
    drop_smaa_targets();
    const VkImageUsageFlags drawn = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    if (!create_image(w, h, kColorFormat, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_IMAGE_ASPECT_COLOR_BIT, smaa_color_) ||
        !create_image(w, h, kColorFormat, drawn, VK_IMAGE_ASPECT_COLOR_BIT, smaa_edges_) ||
        !create_image(w, h, kColorFormat, drawn, VK_IMAGE_ASPECT_COLOR_BIT, smaa_weights_) ||
        !make_post_framebuffer(smaa_edges_, smaa_edges_fb_) || !make_post_framebuffer(smaa_weights_, smaa_weights_fb_)) {
        return fail("no images");
    }
    for (const Image *i : {&smaa_color_, &smaa_edges_, &smaa_weights_}) initialize_layout(cmd, i->image, VK_IMAGE_ASPECT_COLOR_BIT);
    return true;
}

// SMAA 1x on what is drawn in `rt` so far (the 3D of the picture): the visible 480x272 at the internal resolution is
// copied out (so the unused columns past 480 cannot bleed into its edges), and the blended picture drawn back over it.
void VulkanBackend::apply_smaa(Target &rt) {
    if (failed_ || smaa_failed_ || rt.framebuffer == VK_NULL_HANDLE) return;
    const std::uint32_t s = static_cast<std::uint32_t>(scale_);
    const std::uint32_t w = std::min(480u, rt.width) * s, h = std::min(272u, rt.height) * s;
    if (w == 0 || h == 0 || w > rt.color.width || h > rt.color.height) return;
    end_pass();
    if (!ensure_smaa(w, h)) return;
    VkCommandBuffer cmd = frames_[static_cast<std::size_t>(current_frame_)].main;
    barrier(cmd); // what read the images last is done
    VkImageCopy copy{};
    copy.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.dstSubresource = copy.srcSubresource;
    copy.extent = {w, h, 1};
    api_.vkCmdCopyImage(cmd, rt.color.image, VK_IMAGE_LAYOUT_GENERAL, smaa_color_.image, VK_IMAGE_LAYOUT_GENERAL, 1, &copy);
    barrier(cmd);
    const float fw = static_cast<float>(w), fh = static_cast<float>(h);
    const PostConstants metrics{{1.0f / fw, 1.0f / fh, fw, fh, 0.0f, 0.0f, 0.0f, 0.0f}};
    const VkSampler linear = samplers_[1 | 2 | 4];
    const VkExtent2D area{w, h};
    const VkDescriptorSet edges[1] = {descriptor_for(smaa_color_.view, linear)};
    const VkDescriptorSet weights[3] = {descriptor_for(smaa_edges_.view, linear), descriptor_for(smaa_area_.view, linear),
                                        descriptor_for(smaa_search_.view, linear)};
    const VkDescriptorSet blend[2] = {descriptor_for(smaa_color_.view, linear), descriptor_for(smaa_weights_.view, linear)};
    for (const VkDescriptorSet set : {edges[0], weights[0], weights[1], weights[2], blend[1]}) {
        if (set == VK_NULL_HANDLE) return;
    }
    post_draw(post_pass_, smaa_edges_fb_, area, smaa_edge_, edges, 1, metrics);
    post_draw(post_pass_, smaa_weights_fb_, area, smaa_weight_, weights, 3, metrics);
    post_draw(target_pass_, rt.framebuffer, area, smaa_blend_, blend, 2, metrics); // its depth is left as it is
}

// The in-game menu's background, made from `picture` (its part up to uv_max, shown at `aspect`) for a window of `window`'s size: the picture
// cropped to the window's shape (not stretched) and shrunk, blurred horizontally and vertically three times, wider each
// time, and darkened, as the OpenGL renderer does it. Shown stretched over the whole window. The same picture shown again
// (tick) keeps what was made. nullptr when it cannot be made (the picture is shown as it is then).
const VulkanBackend::Image *VulkanBackend::blur(const Image &picture, float uv_max_x, float uv_max_y, float aspect, VkExtent2D window) {
    if (blur_failed_ || failed_ || window.width == 0 || window.height == 0 || aspect <= 0.0f) return nullptr;
    if (redraw_only_ && blur_ready_ && blur_window_.width == window.width && blur_window_.height == window.height) return &blur_[0];
    VkCommandBuffer cmd = frames_[static_cast<std::size_t>(current_frame_)].main;
    if (blur_pipeline_ == VK_NULL_HANDLE) {
        const VkImageUsageFlags usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        if (ensure_post()) {
            blur_pipeline_ = make_post_pipeline(shader_module(vk::kBlurVertSpirv, sizeof vk::kBlurVertSpirv),
                                                shader_module(vk::kBlurFragSpirv, sizeof vk::kBlurFragSpirv), post_pass_);
        }
        bool made = blur_pipeline_ != VK_NULL_HANDLE;
        for (int i = 0; made && i < 2; ++i) {
            made = create_image(kBlurW, kBlurH, kColorFormat, usage, VK_IMAGE_ASPECT_COLOR_BIT, blur_[i]) &&
                   make_post_framebuffer(blur_[i], blur_fb_[i]);
            if (made) initialize_layout(cmd, blur_[i].image, VK_IMAGE_ASPECT_COLOR_BIT);
        }
        if (!made) {
            std::fprintf(stderr, "[vulkan] the menu's blurred background cannot be made: the picture is shown as it is\n");
            blur_failed_ = true;
            return nullptr;
        }
    }
    const VkSampler linear = samplers_[1 | 2 | 4];
    const VkDescriptorSet sets[3] = {descriptor_for(picture.view, linear), descriptor_for(blur_[0].view, linear),
                                     descriptor_for(blur_[1].view, linear)};
    for (const VkDescriptorSet set : sets) {
        if (set == VK_NULL_HANDLE) return nullptr;
    }
    barrier(cmd); // the last picture shown from them is done
    // The picture's part the window's shape covers: wider than the picture, its top and bottom are cropped; taller, its sides.
    const float shape = static_cast<float>(window.width) / static_cast<float>(window.height);
    float off_x = 0.0f, off_y = 0.0f, scale_x = 1.0f, scale_y = 1.0f;
    if (shape > aspect) {
        scale_y = aspect / shape;
        off_y = (1.0f - scale_y) * 0.5f;
    } else {
        scale_x = shape / aspect;
        off_x = (1.0f - scale_x) * 0.5f;
    }
    const VkExtent2D area{kBlurW, kBlurH};
    const PostConstants shrink{{off_x * uv_max_x, off_y * uv_max_y, scale_x * uv_max_x, scale_y * uv_max_y, 0.0f, 0.0f, 1.0f, 0.0f}};
    post_draw(post_pass_, blur_fb_[0], area, blur_pipeline_, &sets[0], 1, shrink);
    const float widths[3] = {1.0f, 2.0f, 4.0f};
    int from = 0;
    for (const float width : widths) {
        for (int vertical = 0; vertical < 2; ++vertical) {
            const bool last = width == widths[2] && vertical == 1;
            const PostConstants pass{{0.0f, 0.0f, 1.0f, 1.0f, vertical != 0 ? 0.0f : width / static_cast<float>(kBlurW),
                                      vertical != 0 ? width / static_cast<float>(kBlurH) : 0.0f, last ? 0.55f : 1.0f, 0.0f}};
            post_draw(post_pass_, blur_fb_[1 - from], area, blur_pipeline_, &sets[1 + from], 1, pass);
            from = 1 - from;
        }
    }
    blur_ready_ = true;
    blur_window_ = window;
    return &blur_[from]; // blur_[0], after an even number of passes
}

} // namespace

std::unique_ptr<gpu::Backend> make_vulkan_backend(vk::Context &context, vk::Presenter *presenter, int scale,
                                                  psprecomp::GuestMemory &memory, TextureFilter texture_filter,
                                                  OverlayImage *overlay, LiveSettings *live) {
    auto backend = std::make_unique<VulkanBackend>(context, presenter, scale, memory, texture_filter, overlay, live);
    if (!backend->init()) {
        std::fprintf(stderr, "[vulkan] the renderer could not start\n");
        return nullptr;
    }
    return backend;
}

} // namespace mhf::psp
