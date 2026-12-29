#include "code_mods.hpp"

#include "interpreter.hpp"

#include "psprecomp/common.hpp"

#include <algorithm>
#include <cstdio>
#include <iterator>
#include <utility>

namespace mhf::psp {

using mhf::mhfu::CodeBlock;

namespace {
constexpr std::uint32_t kReturnTo = 0x08000004u; // where a mod's code returns to: no code of anyone's is there
} // namespace

CodeMods::CodeMods(Runtime &rt) : rt_(rt), bits_((rt.options().ram_size + 31u) / 32u) {}

void CodeMods::set(std::uint32_t function, bool on) {
    const std::uint32_t word = (function - kFirst) >> 2u;
    if ((word >> 3u) >= bits_.size()) return;
    const auto bit = static_cast<std::uint8_t>(1u << (word & 7u));
    if (on) bits_[word >> 3u] |= bit;
    else bits_[word >> 3u] &= static_cast<std::uint8_t>(~bit);
}

void CodeMods::written(std::uint32_t address, std::uint32_t size) {
    address &= 0x3FFFFFFFu;
    const std::uint32_t last = address + size - 1u;
    for (std::uint32_t word = address & ~3u; word <= last; word += 4u) {
        const Program *program = rt_.program_at(word);
        if (program == nullptr) continue;
        const auto next = std::upper_bound(program->functions.begin(), program->functions.end(), word,
                                           [](std::uint32_t a, const FunctionEntry &e) { return a < e.address; });
        if (next != program->functions.begin()) set(std::prev(next)->address, true);
        // Code shared by several functions is in each of them (docs/04-recompiler.md section 3).
        for (const FunctionReach &r : program->reach) {
            if (word >= r.first && word <= r.last) set(r.entry, true);
        }
    }
}

void CodeMods::place(const std::vector<CodeBlock> &blocks, std::map<std::size_t, std::uint32_t> *once) {
    auto &memory = rt_.memory();
    std::uint32_t main = 0;
    const auto own_code = [&](const CodeBlock &b) -> std::uint32_t {
        const auto at = rt_.allocate_kernel_block("mod", static_cast<std::uint32_t>(b.bytes.size()));
        if (!at) {
            std::fprintf(stderr, "[mods] no memory left for a mod's code (%zu bytes)\n", b.bytes.size());
            return 0;
        }
        memory.copy_in(*at, b.bytes);
        if (b.run) to_run_.push_back(*at);
        return *at;
    };
    for (const CodeBlock &b : blocks) {
        const std::uint32_t size = static_cast<std::uint32_t>(b.kind == CodeBlock::Kind::Hook ? 4u + 4u * b.nops : b.bytes.size());
        if (b.kind == CodeBlock::Kind::Main) {
            const auto known = ids_.find(b.id);
            main = known != ids_.end() ? known->second : own_code(b);
            if (main != 0) ids_.emplace(b.id, main);
        } else if (b.kind == CodeBlock::Kind::Init) {
            const auto index = static_cast<std::size_t>(&b - blocks.data());
            if (once != nullptr && once->contains(index)) {
                memory.copy_in((*once)[index], b.bytes);
                to_run_.push_back((*once)[index]);
            } else if (const std::uint32_t at = own_code(b); at != 0 && once != nullptr) {
                once->emplace(index, at);
            }
        } else if (!memory.contains(b.address, size)) {
            std::fprintf(stderr, "[mods] a mod writes outside the memory, at %s\n", psprecomp::hex32(b.address).c_str());
        } else if (b.kind == CodeBlock::Kind::Patch) {
            memory.copy_in(b.address, b.bytes);
            written(b.address, size);
            if (b.run) to_run_.push_back(b.address);
        } else if (main != 0) {
            memory.store32(b.address, static_cast<std::uint32_t>(b.opcode) << 24u | ((main + b.offset) & 0x0FFFFFFFu) >> 2u);
            for (std::uint32_t i = 1; i <= b.nops; ++i) memory.store32(b.address + 4u * i, 0u);
            written(b.address, size);
        }
    }
}

void CodeMods::add(const std::vector<CodeBlock> &blocks) { place(blocks); }

std::optional<std::size_t> CodeMods::add_options(mhf::mhfu::ModOptions options) {
    const auto count = static_cast<std::uint32_t>(options.options.size());
    const auto at = rt_.allocate_kernel_block("mod options", 4u + 4u * count);
    if (!at) return std::nullopt;
    auto &memory = rt_.memory();
    memory.store32(*at, 0u);
    for (std::uint32_t i = 0; i < count; ++i) {
        const auto &o = options.options[i];
        memory.store32(*at + 4u + 4u * i, mhf::mhfu::value_bits(o, o.value));
    }
    values_.push_back(*at + 4u);
    options_.push_back(std::move(options));
    return options_.size() - 1;
}

void CodeMods::tell_options(std::size_t mod, std::vector<CodeBlock> &blocks) const {
    mhf::mhfu::fill_mark(blocks, values_[mod], static_cast<std::uint32_t>(options_[mod].options.size()));
}

void CodeMods::set_option(std::size_t mod, std::size_t option, int value) {
    auto &o = options_[mod].options[option];
    if (value < o.min || value > o.max || value == o.value) return;
    o.value = value;
    if (!o.live) return;
    auto &memory = rt_.memory();
    memory.store32(values_[mod] + 4u * static_cast<std::uint32_t>(option), mhf::mhfu::value_bits(o, value));
    const std::uint32_t changes = values_[mod] - 4u;
    memory.store32(changes, memory.load32(changes) + 1u);
}

void CodeMods::add_to_overlay(std::int32_t overlay, std::vector<CodeBlock> blocks) {
    auto &all = overlays_[overlay].blocks;
    all.insert(all.end(), std::make_move_iterator(blocks.begin()), std::make_move_iterator(blocks.end()));
}

void CodeMods::replace_overlay(std::int32_t overlay, std::uint32_t load_address, std::vector<std::uint8_t> original) {
    overlays_[overlay].load_address = load_address;
    overlays_[overlay].original = std::move(original);
}

void CodeMods::run(Context &ctx, std::uint32_t address) {
    const Context before = ctx;
    ctx.gpr[29] = (ctx.gpr[29] - 0x200u) & ~15u;
    ctx.gpr[31] = kReturnTo;
    interpret_call(rt_, ctx, address);
    ctx = before;
}

void CodeMods::start(Context &ctx) {
    const std::vector<std::uint32_t> blocks = std::exchange(to_run_, {});
    for (const std::uint32_t address : blocks) run(ctx, address);
}

void CodeMods::overlay_loaded(const Program &overlay, Context *ctx) {
    for (const FunctionEntry &f : overlay.functions) set(f.address, false);
    const auto mods = overlays_.find(overlay.overlay_id);
    if (mods == overlays_.end()) return;
    Overlay &o = mods->second;
    for (std::uint32_t at = 0; at + 4u <= o.original.size(); at += 4u) {
        const std::uint32_t word = o.original[at] | o.original[at + 1] << 8u | o.original[at + 2] << 16u |
                                   static_cast<std::uint32_t>(o.original[at + 3]) << 24u;
        if (rt_.memory().load32(o.load_address + at) != word) written(o.load_address + at, 4u);
    }
    place(o.blocks, &o.once);
    if (ctx != nullptr) start(*ctx);
}

} // namespace mhf::psp
