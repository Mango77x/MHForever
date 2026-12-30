// The PICA200's command lists, registers and vertex fetching (docs/15-mh4u-plan.md, M2). Register numbers follow
// 3dbrew's GPU/Internal Registers.

#include "pica.hpp"

#include "guest_memory.hpp"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstring>
#include <thread>

namespace mhf::ctr {

namespace {

constexpr std::uint32_t kOutputTotal = 0x04F;
constexpr std::uint32_t kOutputMap = 0x050;
constexpr std::uint32_t kProcTexIndex = 0x0AF;
constexpr std::uint32_t kProcTexData = 0x0B0;
constexpr std::uint32_t kProcTexDataEnd = 0x0B7;
constexpr std::uint32_t kFogIndex = 0x0E6;
constexpr std::uint32_t kFogData = 0x0E8;
constexpr std::uint32_t kFogDataEnd = 0x0EF;
constexpr std::uint32_t kLightTableIndex = 0x1C5;
constexpr std::uint32_t kLightTableData = 0x1C8;
constexpr std::uint32_t kLightTableDataEnd = 0x1CF;
constexpr std::uint32_t kAttributeBase = 0x200;
constexpr std::uint32_t kAttributeFormatLow = 0x201;
constexpr std::uint32_t kAttributeFormatHigh = 0x202;
constexpr std::uint32_t kAttributeLoaders = 0x203;
constexpr std::uint32_t kIndexArray = 0x227;
constexpr std::uint32_t kVertexCount = 0x228;
constexpr std::uint32_t kGeometryConfig = 0x229;
constexpr std::uint32_t kVertexOffset = 0x22A;
constexpr std::uint32_t kDrawArrays = 0x22E;
constexpr std::uint32_t kDrawElements = 0x22F;
constexpr std::uint32_t kFixedIndex = 0x232;
constexpr std::uint32_t kFixedData = 0x233;
constexpr std::uint32_t kFixedDataEnd = 0x235;
constexpr std::uint32_t kListSize = 0x238;
constexpr std::uint32_t kListAddress = 0x23A;
constexpr std::uint32_t kListJump = 0x23C;
constexpr std::uint32_t kImmediateAttributes = 0x242;
constexpr std::uint32_t kVsComMode = 0x244;
constexpr std::uint32_t kVsOutputTotal = 0x24A;
constexpr std::uint32_t kGsConfig = 0x252;
constexpr std::uint32_t kGsBlock = 0x280;
constexpr std::uint32_t kGsBlockEnd = kGsBlock + 0x2E;
constexpr std::uint32_t kGsInputCount = kGsBlock + 0x09;
constexpr std::uint32_t kGsInputMapLow = kGsBlock + 0x0B;
constexpr std::uint32_t kGsInputMapHigh = kGsBlock + 0x0C;
constexpr std::uint32_t kGsOutputMask = kGsBlock + 0x0D;
constexpr std::uint32_t kVsBlock = 0x2B0;
constexpr std::uint32_t kVsBlockEnd = kVsBlock + 0x2E;
constexpr std::uint32_t kVsInputCount = kVsBlock + 0x09;
constexpr std::uint32_t kVsInputMapLow = kVsBlock + 0x0B;
constexpr std::uint32_t kVsInputMapHigh = kVsBlock + 0x0C;
constexpr std::uint32_t kVsOutputMask = kVsBlock + 0x0D;

constexpr std::uint32_t kByteMasks[16] = {
    0x00000000, 0x000000FF, 0x0000FF00, 0x0000FFFF, 0x00FF0000, 0x00FF00FF, 0x00FFFF00, 0x00FFFFFF,
    0xFF000000, 0xFF0000FF, 0xFF00FF00, 0xFF00FFFF, 0xFFFF0000, 0xFFFF00FF, 0xFFFFFF00, 0xFFFFFFFF};

// Where each of a vertex's values comes from: a shader output's component, or none.
struct VertexPlan {
    std::array<int, 22> from{}; // position 0-3, color 4-7, uv0 8-9, uv1 10-11, uv2 12-13, uv0 w 14, quaternion 15-18, view 19-21

    Pica::Vertex vertex(const std::array<Pica::Vec4, 16>& outputs) const {
        const auto get = [&](std::size_t i) {
            return from[i] < 0 ? 0.0f : outputs[static_cast<std::size_t>(from[i]) / 4][static_cast<std::size_t>(from[i]) % 4];
        };
        Pica::Vertex v;
        v.clip = {get(0), get(1), get(2), get(3)};
        // The hardware takes the absolute value of vertex colors and saturates them before interpolating.
        for (std::size_t i = 0; i < 4; ++i) {
            v.color[i] = std::min(std::fabs(get(4 + i)), 1.0f);
        }
        v.uv = {{{get(8), get(9)}, {get(10), get(11)}, {get(12), get(13)}}};
        v.uv0_w = get(14);
        v.quaternion = {get(15), get(16), get(17), get(18)};
        v.view = {get(19), get(20), get(21)};
        return v;
    }
};

// How the arrays lay a vertex out: each attribute's loader, offset, type and component count.
struct Field {
    std::uint32_t offset, type, count, reg;
};
struct Loader {
    std::uint32_t offset, stride, size;
    std::array<Field, 12> fields;
    std::uint32_t field_count{};
    const std::uint8_t* data{}; // the whole array when it is all in one piece of memory
};

VertexPlan read_plan(const std::array<std::uint32_t, 0x300>& regs, std::uint32_t output_mask) {
    VertexPlan plan;
    plan.from.fill(-1);
    // Output attributes are the output registers the mask enables, in order.
    std::array<int, 16> enabled{};
    int count = 0;
    const std::uint32_t mask = output_mask & 0xFFFF;
    for (int r = 0; r < 16; ++r) {
        if (mask == 0 || (mask >> r & 1)) {
            enabled[static_cast<std::size_t>(count++)] = r;
        }
    }
    const std::uint32_t total = std::min<std::uint32_t>(regs[kOutputTotal] & 7, 7);
    for (std::uint32_t attribute = 0; attribute < total; ++attribute) {
        const std::uint32_t word = regs[kOutputMap + attribute];
        for (std::uint32_t component = 0; component < 4; ++component) {
            const std::uint32_t semantic = word >> (component * 8) & 0x1F;
            const int at = enabled[attribute] * 4 + static_cast<int>(component);
            if (semantic <= 3) plan.from[semantic] = at;                            // position
            else if (semantic >= 4 && semantic <= 7) plan.from[15 + semantic - 4] = at; // quaternion
            else if (semantic >= 18 && semantic <= 20) plan.from[19 + semantic - 18] = at; // view
            else if (semantic >= 8 && semantic <= 11) plan.from[4 + semantic - 8] = at; // color
            else if (semantic == 12 || semantic == 13) plan.from[8 + semantic - 12] = at;
            else if (semantic == 14 || semantic == 15) plan.from[10 + semantic - 14] = at;
            else if (semantic == 16) plan.from[14] = at;
            else if (semantic == 22 || semantic == 23) plan.from[12 + semantic - 22] = at;
        }
    }
    return plan;
}

} // namespace

// A draw waiting for its vertices: all it needs from the registers and shaders of its moment.
struct Pica::Job {
    std::array<std::uint32_t, 0x300> regs;
    ShaderUnit vs;
    ShaderUnit gs;
    VertexPlan plan;
    std::vector<Loader> loaders;
    std::array<Vec4, 16> input_template;
    std::uint32_t base{};
    std::vector<std::uint32_t> distinct; // the vertices named, in the order they first come
    std::vector<std::uint32_t> order;
    std::vector<Vertex> vertices; // grows only: `vertex_count` of them are this draw's
    std::size_t vertex_count{};
    Vertex* out{}; // where its vertices are shaded: the backend's room, or `vertices`
    std::vector<std::array<Vec4, 16>> shaded; // the vertex shader's outputs, for a geometry shader
    bool geometry{};
    bool moved{}; // set_layout_mover
    std::atomic<bool> faulted{false};
    std::atomic<std::uint32_t> waiting{}; // batches of its vertices still to shade
    TableRows tables{};
};

Pica::Pica(GuestMemory& memory, std::function<std::uint32_t(std::uint32_t)> to_virtual)
    : memory_(memory), to_virtual_(std::move(to_virtual)) {
    stream_piece_ = [this](int i) {
        const Task& task = task_chunks_[static_cast<std::size_t>(i) / kTaskChunk][static_cast<std::size_t>(i) % kTaskChunk];
        shade_range(*task.job, task.first, task.end);
        task.job->waiting.fetch_sub(1, std::memory_order_release);
    };
}

Pica::~Pica() = default;

void Pica::run_list(std::uint32_t physical, std::uint32_t size) {
    ++counters_.lists;
    if (backend_ != nullptr) {
        backend_->begin_list();
    }
    std::uint32_t address = physical;
    std::uint32_t bytes = size;
    for (std::uint32_t jumps = 0; jumps < 0x10000; ++jumps) {
        const auto* words = reinterpret_cast<const std::uint32_t*>(memory_.span(to_virtual_(address), bytes));
        if (words == nullptr) {
            break;
        }
        const std::uint32_t count = bytes / 4;
        std::uint32_t i = 0;
        jump_ = false;
        while (i + 1 < count && !jump_) {
            const std::uint32_t first = words[i];
            const std::uint32_t head = words[i + 1];
            i += 2;
            const std::uint32_t reg = head & 0xFFFF;
            const std::uint32_t mask = head >> 16 & 0xF;
            const std::uint32_t extra = std::min(head >> 20 & 0xFF, count - i);
            const bool consecutive = (head >> 31) != 0;
            if (reg >= regs_.size()) {
                break;
            }
            write(reg, first, mask);
            for (std::uint32_t e = 0; e < extra; ++e) {
                const std::uint32_t target = consecutive ? reg + 1 + e : reg;
                if (target < regs_.size()) {
                    write(target, words[i + e], mask);
                }
            }
            i += extra;
            i += (extra & 1); // a command is padded to whole pairs of words
        }
        if (!jump_) {
            break;
        }
        address = jump_address_;
        bytes = jump_size_;
    }
    flush_immediate();
    run_jobs();
    if (backend_ != nullptr) {
        backend_->end_list();
    }
}

void Pica::write(std::uint32_t reg, std::uint32_t value, std::uint32_t mask) {
    if (!immediate_vertices_.empty() && (reg < kFixedData || reg > kFixedDataEnd)) {
        flush_immediate();
    }
    const std::uint32_t bits = kByteMasks[mask];
    const std::uint32_t merged = (regs_[reg] & ~bits) | (value & bits);
    regs_[reg] = merged;

    switch (reg) {
    case kDrawArrays:
    case kDrawElements:
        draw(reg == kDrawElements);
        return;
    case kListJump:
    case kListJump + 1: {
        const std::uint32_t channel = reg - kListJump;
        jump_size_ = (regs_[kListSize + channel] & 0x1FFFFF) * 8;
        jump_address_ = (regs_[kListAddress + channel] & 0x1FFFFFFF) * 8;
        jump_ = true;
        return;
    }
    case kFixedIndex:
        fixed_words_ = 0;
        immediate_next_ = 0;
        return;
    default:
        break;
    }
    if (reg >= kFixedData && reg <= kFixedDataEnd) {
        fixed_staging_[fixed_words_++] = merged;
        if (fixed_words_ < 3) {
            return;
        }
        fixed_words_ = 0;
        const auto& s = fixed_staging_; // as float uniforms: four 24-bit floats in three words, w first
        const Vec4 attribute = {float24(s[2] & 0xFFFFFF), float24((s[1] & 0xFFFF) << 8 | s[2] >> 24),
                                float24((s[0] & 0xFF) << 16 | s[1] >> 16), float24(s[0] >> 8)};
        const std::uint32_t index = regs_[kFixedIndex] & 0xF;
        if (index < 15) {
            fixed_[index] = attribute;
            regs_[kFixedIndex] = (regs_[kFixedIndex] & ~0xFu) | (index + 1);
        } else { // immediate mode: attributes arrive in order, and the last completes a vertex
            immediate_[immediate_next_] = attribute;
            if (immediate_next_ < (regs_[kImmediateAttributes] & 0xF)) {
                ++immediate_next_;
            } else {
                immediate_next_ = 0;
                immediate_vertices_.push_back(immediate_);
            }
        }
        return;
    }
    if (reg >= kProcTexData && reg <= kProcTexDataEnd) {
        proctex_.write(regs_[kProcTexIndex], merged);
    } else if (reg >= kLightTableData && reg <= kLightTableDataEnd) {
        light_tables_.write(regs_[kLightTableIndex], merged);
    } else if (reg >= kFogData && reg <= kFogDataEnd) {
        fog_table_.write(regs_[kFogIndex], merged);
    } else if (reg >= kGsBlock && reg <= kGsBlockEnd) {
        gs_.configure(reg - kGsBlock, merged);
    } else if (reg >= kVsBlock && reg <= kVsBlockEnd) {
        const std::uint32_t offset = reg - kVsBlock;
        vs_.configure(offset, merged);
        // The geometry unit takes the vertex shader's program and descriptors too, unless it is configured on its own.
        if (offset >= 0x1B && offset <= 0x2D && (regs_[kVsComMode] & 1) == 0) {
            gs_.configure(offset, merged);
        }
    }
}

void Pica::flush_immediate() {
    if (immediate_vertices_.empty()) {
        return;
    }
    const std::uint64_t map = regs_[kVsInputMapLow] | static_cast<std::uint64_t>(regs_[kVsInputMapHigh]) << 32;
    const VertexPlan plan = read_plan(regs_, regs_[kVsOutputMask]);
    vs_.decode();
    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> order;
    for (const auto& attributes : immediate_vertices_) {
        std::array<Vec4, 16> input{};
        std::array<Vec4, 16> output;
        for (std::size_t id = 0; id <= (regs_[kVsInputCount] & 0xF); ++id) {
            input[map >> (id * 4) & 0xF] = attributes[id];
        }
        vs_.run(input, output);
        order.push_back(static_cast<std::uint32_t>(vertices.size()));
        vertices.push_back(plan.vertex(output));
    }
    immediate_vertices_.clear();
    run_jobs();
    if (backend_ != nullptr) {
        const TableRows tables = backend_->capture(proctex_, light_tables_, fog_table_);
        backend_->draw({&regs_, &vertices, &order, false, &tables, vertices.size(), vertices.data()});
    } else {
        draw_vertices(vertices, order);
    }
}

void Pica::draw(bool indexed) {
    ++counters_.draws;
    const bool geometry = (regs_[kGeometryConfig] & 3) == 2;
    if (geometry && (regs_[kGsConfig] & 0xFF) != 0) {
        ++counters_.skipped; // only the geometry shader mode that takes a fixed number of attributes is written
        return;
    }
    const std::uint32_t count = regs_[kVertexCount];
    const std::uint32_t base = (regs_[kAttributeBase] & 0x0FFFFFFF) << 3;
    const std::uint64_t formats = regs_[kAttributeFormatLow] | static_cast<std::uint64_t>(regs_[kAttributeFormatHigh]) << 32;
    const std::uint64_t map = regs_[kVsInputMapLow] | static_cast<std::uint64_t>(regs_[kVsInputMapHigh]) << 32;
    const std::uint32_t inputs = std::min<std::uint32_t>((regs_[kVsInputCount] & 0xF) + 1, 12);
    const std::uint32_t fixed_mask = regs_[kAttributeFormatHigh] >> 16 & 0xFFF;

    std::array<int, 16> owner;
    owner.fill(-1);
    for (std::uint32_t id = 0; id < inputs; ++id) {
        owner[id] = static_cast<int>(map >> (id * 4) & 0xF);
    }
    std::array<bool, 12> from_array{};
    // A job from those already sent, so its vectors keep the room they grew.
    std::unique_ptr<Job> job;
    if (spare_jobs_.empty()) {
        job = std::make_unique<Job>();
    } else {
        job = std::move(spare_jobs_.back());
        spare_jobs_.pop_back();
        job->loaders.clear();
        job->distinct.clear();
        job->shaded.clear();
        // vertices keeps its size: a draw that shades as many writes every one, so nothing needs clearing.
        job->faulted = false;
        job->waiting = 0;
    }
    auto& loaders = job->loaders;
    for (std::uint32_t l = 0; l < 12; ++l) {
        const std::uint32_t at = kAttributeLoaders + l * 3;
        const std::uint64_t components = regs_[at + 1] | static_cast<std::uint64_t>(regs_[at + 2] & 0xFFFF) << 32;
        const std::uint32_t component_count = std::min<std::uint32_t>(regs_[at + 2] >> 28 & 0xF, 12);
        if (component_count == 0) {
            continue;
        }
        Loader loader{regs_[at] & 0x0FFFFFFF, regs_[at + 2] >> 16 & 0xFF, 0, {}, 0, nullptr};
        std::uint32_t offset = 0;
        for (std::uint32_t slot = 0; slot < component_count; ++slot) {
            const auto id = static_cast<std::uint32_t>(components >> (slot * 4) & 0xF);
            if (id >= 12) { // padding: aligned to a word, then 4 to 16 bytes
                offset = (offset + 3) / 4 * 4 + (id - 11) * 4;
                continue;
            }
            const auto nibble = static_cast<std::uint32_t>(formats >> (id * 4) & 0xF);
            const std::uint32_t type = nibble & 3;
            const std::uint32_t elements = (nibble >> 2) + 1;
            const std::uint32_t size = type <= 1 ? 1 : type == 2 ? 2 : 4;
            offset = (offset + size - 1) / size * size;
            if (id < inputs && owner[id] >= 0 && loader.field_count < loader.fields.size()) {
                loader.fields[loader.field_count++] = {offset, type, elements, static_cast<std::uint32_t>(owner[id])};
                from_array[id] = true;
            }
            offset += size * elements;
        }
        loader.size = offset;
        if (loader.field_count != 0) {
            loaders.push_back(loader);
        }
    }
    std::array<Vec4, 16> input_template{};
    for (std::uint32_t id = 0; id < inputs; ++id) {
        if (!from_array[id]) {
            input_template[static_cast<std::size_t>(owner[id])] = (fixed_mask >> id & 1) ? fixed_[id] : Vec4{0, 0, 0, 1};
        }
    }

    // The vertices the draw names, each shaded once.
    job->plan = read_plan(regs_, geometry ? regs_[kGsOutputMask] : regs_[kVsOutputMask]);
    std::vector<std::uint32_t>& indices = scratch_indices_;
    indices.resize(count);
    if (indexed) {
        const std::uint32_t config = regs_[kIndexArray];
        const bool wide = (config >> 31) != 0;
        const auto* bytes = memory_.span(to_virtual_(base + (config & 0x0FFFFFFF)), static_cast<std::size_t>(count) * (wide ? 2 : 1));
        if (bytes == nullptr) {
            ++counters_.skipped;
            spare_jobs_.push_back(std::move(job));
            return;
        }
        for (std::uint32_t i = 0; i < count; ++i) {
            indices[i] = wide ? static_cast<std::uint32_t>(bytes[i * 2] | bytes[i * 2 + 1] << 8) : bytes[i];
        }
    } else {
        for (std::uint32_t i = 0; i < count; ++i) {
            indices[i] = regs_[kVertexOffset] + i;
        }
    }
    job->order.resize(count);
    std::uint32_t highest = 0;
    if (!indexed) { // every vertex once, in order
        job->distinct.assign(indices.begin(), indices.end());
        for (std::uint32_t i = 0; i < count; ++i) {
            job->order[i] = i;
        }
        highest = count != 0 ? indices[count - 1] : 0;
    } else {
        // Each index's place among the distinct ones, valid where its mark is this draw's: the table is never cleared.
        highest = indices.empty() ? 0 : *std::max_element(indices.begin(), indices.end());
        if (scratch_seen_.size() <= highest) {
            scratch_seen_.resize(highest + 1);
            scratch_marks_.resize(highest + 1, 0);
        }
        if (++mark_ == 0) { // after four billion draws
            std::fill(scratch_marks_.begin(), scratch_marks_.end(), 0u);
            mark_ = 1;
        }
        for (std::uint32_t i = 0; i < count; ++i) {
            const std::uint32_t index = indices[i];
            if (scratch_marks_[index] != mark_) {
                scratch_marks_[index] = mark_;
                scratch_seen_[index] = static_cast<std::int32_t>(job->distinct.size());
                job->distinct.push_back(index);
            }
            job->order[i] = static_cast<std::uint32_t>(scratch_seen_[index]);
        }
    }
    for (Loader& loader : loaders) {
        const std::size_t last = highest;
        loader.data = memory_.span(to_virtual_(base + loader.offset), last * loader.stride + std::min<std::size_t>(loader.size, 256));
    }
    vs_.decode();
    // Its vertices are read back, so they do not go straight where the graphics card reads them.
    job->moved = layout_move_ != nullptr && job->distinct.size() <= kLayoutVertices && layout_ask_(vs_.floats);
    if (geometry) {
        gs_.decode();
        job->shaded.resize(job->distinct.size());
        job->vertices.clear(); // the geometry shader's triangles are added to it
        job->gs.copy_for_run(gs_);
    } else {
        job->vertex_count = job->distinct.size();
        job->out = backend_ != nullptr && !job->moved ? backend_->vertex_room(job->vertex_count) : nullptr;
        if (job->out == nullptr) {
            if (job->vertices.size() < job->distinct.size()) {
                job->vertices.resize(job->distinct.size()); // new room is zeroed, so it only ever grows
            }
            job->out = job->vertices.data();
        }
    }
    job->geometry = geometry;
    job->base = base;
    job->input_template = input_template;
    job->vs.copy_for_run(vs_);
    if (vertex_patch_ != nullptr) vertex_patch_(job->vs.floats);
    job->regs = regs_;
    if (backend_ != nullptr) {
        job->tables = backend_->capture(proctex_, light_tables_, fog_table_);
    }
    jobs_.push_back(std::move(job));
    if (backend_ != nullptr) {
        publish(*jobs_.back());
        finish_ready(); // the draws shaded while the list was read go out now, not all at its end
    }
    if (backend_ == nullptr || jobs_.size() >= 1024) {
        run_jobs();
    }
}

// The screens lie on their side: across them is the clip space's y.
void Pica::widen_full_screen(Vertex* vertices, std::size_t count) const {
    // Flat on the screen, or held up in front of the camera: every corner at the same distance.
    const float w = vertices[0].clip[3];
    if (!(w > 0)) return;
    const float edge = layout_width_ * 0.995f * w, height = 0.995f * w;
    bool left = false, right = false, top = false, bottom = false, whole = true;
    for (std::size_t i = 0; i < count; ++i) {
        const Vec4& at = vertices[i].clip;
        whole = whole && std::abs(at[1]) >= 0.995f * w;
        if (std::abs(at[3] - w) > w * 0.005f) return;
        const bool on_left = at[1] <= -edge, on_right = at[1] >= edge, on_top = at[0] >= height, on_bottom = at[0] <= -height;
        if (!(on_left || on_right)) return; // a corner between the sides (between top and bottom: a gradient in bands)
        left = left || on_left;
        right = right || on_right;
        top = top || on_top;
        bottom = bottom || on_bottom;
    }
    if (top && bottom && left != right && w == 1.0f) {
        // A border the game draws beside its screen, which the widened picture would show: nothing is drawn.
        for (std::size_t i = 0; i < count; ++i) vertices[i].clip = {0, 0, 0, 1};
        return;
    }
    if (!(left && right && top && bottom) || whole) return; // whole: it was not narrowed, and reaches the sides as it is
    for (std::size_t i = 0; i < count; ++i) vertices[i].clip[1] /= layout_width_;
}

void Pica::shade_range(Job& job, std::size_t first, std::size_t end) {
    std::array<std::uint8_t, 256> buffer{};
    // A vertex's input registers, from the arrays the loaders read.
    const auto gather = [&](std::uint32_t index, std::array<Vec4, 16>& input) {
        input = job.input_template;
        for (const Loader& loader : job.loaders) {
            const std::uint8_t* vertex = loader.data + static_cast<std::size_t>(index) * loader.stride;
            if (loader.data == nullptr) {
                memory_.read(to_virtual_(job.base + loader.offset + index * loader.stride), buffer.data(), std::min<std::size_t>(loader.size, buffer.size()));
                vertex = buffer.data();
            }
            for (std::uint32_t f = 0; f < loader.field_count; ++f) {
                const Field& field = loader.fields[f];
                Vec4 value{0, 0, 0, 1};
                const std::uint8_t* p = vertex + field.offset;
                for (std::uint32_t e = 0; e < field.count; ++e) {
                    switch (field.type) {
                    case 0: value[e] = static_cast<std::int8_t>(p[e]); break;
                    case 1: value[e] = p[e]; break;
                    case 2: value[e] = static_cast<std::int16_t>(p[e * 2] | p[e * 2 + 1] << 8); break;
                    default: std::memcpy(&value[e], p + e * 4, 4); break;
                    }
                }
                input[field.reg] = value;
            }
        }
    };
    std::array<Vertex, 8> rectangle; // a draw of one, or of the same one twice, looked at whole before it goes where the graphics card reads it
    const bool may_fill = layout_width_ != 0 && !job.geometry && first == 0 && end == job.distinct.size() && end >= 3 && end <= rectangle.size();
    const auto keep = [&](std::size_t at, const std::array<Vec4, 16>& output) {
        if (job.geometry) {
            job.shaded[at] = output;
        } else if (may_fill) {
            rectangle[at] = job.plan.vertex(output);
        } else {
            job.out[at] = job.plan.vertex(output);
        }
    };
    try {
        std::size_t at = first;
        // Four vertices at a time where the processor can and the four take the same branches.
        if (!job.geometry) {
            ShaderUnit::Registers4 inputs;
            ShaderUnit::Registers4 outputs;
            for (; at + 4 <= end; at += 4) {
                for (std::size_t l = 0; l < 4; ++l) {
                    gather(job.distinct[at + l], inputs[l]);
                }
                if (!job.vs.run4(inputs, outputs)) {
                    break;
                }
                for (std::size_t l = 0; l < 4; ++l) {
                    keep(at + l, outputs[l]);
                }
            }
        }
        for (; at < end; ++at) {
            std::array<Vec4, 16> input;
            gather(job.distinct[at], input);
            std::array<Vec4, 16> output;
            job.vs.run(input, output);
            keep(at, output);
        }
        if (may_fill) {
            widen_full_screen(rectangle.data(), end);
            std::copy_n(rectangle.begin(), end, job.out);
        }
    } catch (const GuestFault&) {
        job.faulted = true;
    }
}

void Pica::publish(Job& job) {
    if (!streaming_) {
        if (!stream_begin(stream_piece_)) {
            job.waiting = 0;
            return; // no other cores: run_jobs() shades it
        }
        streaming_ = true;
        task_count_ = tasks_published_ = vertices_unpublished_ = 0;
    }
    constexpr std::size_t kBatch = 256;
    const std::size_t size = job.distinct.size();
    job.waiting = static_cast<std::uint32_t>((size + kBatch - 1) / kBatch); // before any of its pieces is published
    for (std::size_t first = 0; first < size; first += kBatch) {
        std::unique_ptr<Task[]>& chunk = task_chunks_[task_count_ / kTaskChunk];
        if (chunk == nullptr) {
            chunk = std::make_unique<Task[]>(kTaskChunk);
        }
        chunk[task_count_ % kTaskChunk] = {&job, first, std::min(first + kBatch, size)};
        ++task_count_;
    }
    // Published some at a time: waking a thread for every small draw would cost this thread more than it saves.
    vertices_unpublished_ += size;
    if (vertices_unpublished_ >= 512) {
        stream_add(static_cast<int>(task_count_ - tasks_published_));
        tasks_published_ = task_count_;
        vertices_unpublished_ = 0;
    }
}

void Pica::run_jobs() {
    if (jobs_.empty()) {
        return;
    }
    if (streaming_) {
        // The other cores have been shading since the first draw of the list: what is left is shared, and the draws go
        // out in order as theirs are done.
        if (task_count_ > tasks_published_) {
            stream_add(static_cast<int>(task_count_ - tasks_published_));
            tasks_published_ = task_count_;
        }
        for (; finished_ < jobs_.size(); ++finished_) {
            Job& job = *jobs_[finished_];
            while (job.waiting.load(std::memory_order_acquire) != 0) {
                if (!stream_help()) {
                    std::this_thread::yield();
                }
            }
            if (job.faulted) {
                ++counters_.skipped;
            } else {
                finish_job(job);
            }
        }
        stream_end();
        streaming_ = false;
    } else {
        // No backend (the software fill, which runs a draw at a time) or no other cores: shaded here, over the cores.
        std::vector<Task> tasks;
        for (const auto& job : jobs_) {
            const std::size_t size = job->distinct.size();
            job->waiting = 0;
            for (std::size_t first = 0; first < size; first += 256) {
                tasks.push_back({job.get(), first, std::min<std::size_t>(first + 256, size)});
            }
        }
        parallel(static_cast<int>(tasks.size()), [&](int i) {
            const Task& task = tasks[static_cast<std::size_t>(i)];
            shade_range(*task.job, task.first, task.end);
        });
        for (const auto& job : jobs_) {
            if (job->faulted) {
                ++counters_.skipped;
            } else {
                finish_job(*job);
            }
        }
    }
    for (auto& job : jobs_) {
        spare_jobs_.push_back(std::move(job));
    }
    jobs_.clear();
    finished_ = 0;
}

void Pica::finish_ready() {
    for (; finished_ < jobs_.size(); ++finished_) {
        Job& job = *jobs_[finished_];
        if (job.waiting.load(std::memory_order_acquire) != 0) {
            return;
        }
        if (job.faulted) {
            ++counters_.skipped;
        } else {
            finish_job(job);
        }
    }
}

void Pica::finish_job(Job& job) {
    const auto send = [&](const std::vector<std::uint32_t>& order, bool list) {
        if (backend_ != nullptr) {
            counters_.triangles += order.size() / 3;
            backend_->draw({&job.regs, &job.vertices, &order, list, &job.tables, job.geometry ? job.vertices.size() : job.vertex_count,
                            job.geometry ? job.vertices.data() : job.out});
        } else {
            draw_vertices(job.vertices, order, list);
        }
    };
    if (!job.geometry) {
        if (job.moved && layout_move_ != nullptr && !job.faulted && job.vertex_count > 0) layout_move_(job.out, job.vertex_count);
        send(job.order, false);
        return;
    }

    // The geometry shader takes the vertices' output attributes as they come, some at a time, as its inputs.
    const auto& regs = job.regs;
    const std::uint32_t vs_mask = regs[kVsOutputMask] & 0xFFFF;
    const std::uint32_t per_vertex = (regs[kVsOutputTotal] & 0xF) + 1;
    const std::uint32_t per_invocation = (regs[kGsInputCount] & 0xF) + 1;
    const std::uint64_t gs_map = regs[kGsInputMapLow] | static_cast<std::uint64_t>(regs[kGsInputMapHigh]) << 32;
    std::vector<Vec4> pending;
    std::vector<std::uint32_t> list;
    for (const std::uint32_t at : job.order) {
        std::uint32_t taken = 0;
        for (std::uint32_t r = 0; r < 16 && taken < per_vertex; ++r) {
            if (vs_mask == 0 || (vs_mask >> r & 1)) {
                pending.push_back(job.shaded[at][r]);
                ++taken;
            }
        }
        if (pending.size() < per_invocation) {
            continue;
        }
        std::array<Vec4, 16> input{};
        for (std::uint32_t id = 0; id < per_invocation; ++id) {
            input[gs_map >> (id * 4) & 0xF] = pending[id];
        }
        pending.clear();
        geometry_unit_.triangles.clear();
        job.gs.run(input, geometry_outputs_, &geometry_unit_);
        const std::size_t before = job.vertices.size();
        for (const auto& triangle : geometry_unit_.triangles) {
            for (const auto& outputs : triangle) {
                list.push_back(static_cast<std::uint32_t>(job.vertices.size()));
                job.vertices.push_back(job.plan.vertex(outputs));
            }
        }
        if (layout_width_ != 0 && job.vertices.size() - before == 6) widen_full_screen(job.vertices.data() + before, 6);
    }
    if (job.moved && layout_move_ != nullptr && !job.vertices.empty()) layout_move_(job.vertices.data(), job.vertices.size());
    send(list, true);
}

} // namespace mhf::ctr
