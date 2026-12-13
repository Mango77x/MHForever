#pragma once

// Puts pictures in the window through the Vulkan swapchain (issue #216): each one letterboxed to its shape, the first
// opaque over black, the rest (an overlay) blended over it.
//
// Two ways to use it. A renderer that records its own command buffers acquires an image, records the presentation pass
// into its own command buffer, submits it signalling rendered(index) and presents. A caller with a picture in memory
// (the software renderer's 480x272 frame) only calls show(), which does all of that with its own command buffers.
// The swapchain is never waited for: pacing comes from the emulated vblank (MAILBOX or IMMEDIATE, FIFO when the
// driver offers nothing else).

#include "vk_context.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

namespace mhf::psp::vk {

class Presenter {
public:
    // One picture of the presentation pass.
    struct Layer {
        VkDescriptorSet set{}; // the picture with one of sampler(), allocated with set_layout()
        float uv_max[2]{1.0f, 1.0f}; // the part of it shown (from the top left)
        float aspect = 480.0f / 272.0f; // the shape it is letterboxed to in the window
        float alpha = -1.0f; // < 0: opaque; otherwise a premultiplied overlay faded to this much
    };

    // Returns nullptr (after logging why) when the context has no surface or no swapchain can be made.
    // `pixel_size` gives the window's drawing area in pixels, for surfaces that leave the swapchain's size to the caller.
    [[nodiscard]] static std::unique_ptr<Presenter> create(Context &context, std::function<void(int &, int &)> pixel_size);
    ~Presenter();
    Presenter(const Presenter &) = delete;
    Presenter &operator=(const Presenter &) = delete;

    [[nodiscard]] VkDescriptorSetLayout set_layout() const { return set_layout_; }
    [[nodiscard]] VkSampler sampler(bool linear) const { return samplers_[linear ? 1 : 0]; }

    // ---- for a renderer with its own command buffers
    // The next swapchain image, signalling `acquired` once it can be drawn into. False when there is none to draw into
    // now (a minimized window, a swapchain being made again): show nothing this time.
    bool acquire(VkSemaphore acquired, std::uint32_t &index);
    // Records the presentation pass into `cmd` (outside any render pass).
    void record(VkCommandBuffer cmd, std::uint32_t index, const Layer *layers, std::size_t count);
    // What the submit of that command buffer must signal, and present() waits for.
    [[nodiscard]] VkSemaphore rendered(std::uint32_t index) const { return rendered_[index]; }
    // Queues the image for the window. False when the device is lost.
    bool present(std::uint32_t index);

    // ---- for a picture in memory: `pixels` holds width x height RGBA8 values (R in the low byte), `stride` per row.
    // Shown at the PSP's 480:272 with nearest filtering, as the host's 2D renderer shows it. False when the device is lost.
    bool show(const std::uint32_t *pixels, int width, int height, int stride);

    // ---- tests and debugging
    // The next picture recorded is also copied out of the swapchain image (where the surface allows it); take_capture
    // then waits for the GPU and hands it over as RGBA8 with the window's size. False when there is none.
    void request_capture() { capture_requested_ = true; }
    bool take_capture(std::vector<std::uint32_t> &rgba, std::uint32_t &width, std::uint32_t &height);
    [[nodiscard]] VkPresentModeKHR present_mode() const { return c_.present_mode; }

private:
    Presenter(Context &context, std::function<void(int &, int &)> pixel_size)
        : c_(context), api_(context.api), dev_(context.device), pixel_size_(std::move(pixel_size)) {}
    bool init();
    bool recreate_swapchain();
    void destroy_swapchain_resources();
    [[nodiscard]] VkExtent2D window_extent() const;
    VkPipeline make_pipeline(bool blend);
    bool create_buffer(VkDeviceSize size, VkBufferUsageFlags usage, VkBuffer &buffer, VkDeviceMemory &memory, void *&mapped);

    Context &c_;
    const Api &api_;
    VkDevice dev_;
    std::function<void(int &, int &)> pixel_size_;

    VkRenderPass pass_{};
    VkDescriptorSetLayout set_layout_{};
    VkPipelineLayout layout_{};
    VkShaderModule vs_{}, fs_{};
    VkPipeline opaque_{}, blended_{};
    std::array<VkSampler, 2> samplers_{}; // nearest, linear; both clamp to the edge
    std::vector<VkImageView> views_;
    std::vector<VkFramebuffer> framebuffers_;
    std::vector<VkSemaphore> rendered_;
    VkExtent2D last_window_{};
    bool stale_{};
    bool lost_{};

    // show(): its own frames in flight
    struct Frame {
        VkCommandBuffer cmd{};
        VkFence fence{};
        VkSemaphore acquired{};
        bool submitted{};
        VkBuffer staging{};
        VkDeviceMemory staging_memory{};
        void *mapped{};
        VkImage image{};
        VkDeviceMemory image_memory{};
        VkImageView view{};
        VkDescriptorSet set{};
        bool image_ready{};
    };
    bool prepare_frames();
    VkCommandPool pool_{};
    VkDescriptorPool descriptor_pool_{};
    std::array<Frame, 2> frames_{};
    std::size_t frame_{};
    bool frames_ready_{};

    // captures
    bool capture_requested_{}, capture_recorded_{};
    VkBuffer capture_buffer_{};
    VkDeviceMemory capture_memory_{};
    void *capture_mapped_{};
    VkDeviceSize capture_size_{};
    VkExtent2D capture_extent_{};
};

} // namespace mhf::psp::vk
