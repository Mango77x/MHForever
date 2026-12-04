// Developer-only test. Execute the locally recompiled HP function on disposable actor fixtures.
#include "check.hpp"
#include "local_invincibility.hpp"
#include "mini_toml.hpp"
#include "offline_cheats_build.hpp"
#include "psprecomp/sha256.hpp"

namespace mhf::psp::generated {
std::span<const Program *const> mhfu_programs();
}

int main(int argc, char **argv) {
    using namespace mhf::psp;
    namespace debug = mhf::mhfu::debug;
    namespace region = generated::mhfu_region_data;
    namespace toml = recomp::toml;
    if (argc != 3 || psprecomp::sha256_file(argv[1]) != MHF_DEBUG_EXE_SHA256) return 1;
    const auto symbols = toml::parse_file(argv[2]);
    const auto entry = toml::to_integer(symbols.tables.at("functions").at("mh_player_health_delta"));
    RuntimeOptions options;
    options.disable_network = true;
    Runtime rt(options);
    rt.load_elf(argv[1]);
    rt.add_program(*generated::mhfu_programs().front());
    rt.register_hook("mh_player_health_delta", &debug::on_health_delta);
    const auto apply = rt.lookup(static_cast<std::uint32_t>(entry));
    if (!apply) return 1;
    auto &memory = rt.memory();
    const auto system = rt.allocate_kernel_block("system", 0x100).value();
    const auto manager = rt.allocate_kernel_block("manager", 0x100).value();
    const auto local = rt.allocate_kernel_block("hunter", 0x1000).value();
    const auto other = rt.allocate_kernel_block("second actor", 0x1000).value();
    Context ctx{};
    ctx.gpr[29] = rt.allocate_kernel_block("stack", 0x1000).value() + 0xff0;
    memory.store32(*region::mh_game_sys, system);
    memory.store32(*region::mh_player_manager, manager);
    memory.store32(manager + 0x0c, local);
    auto health_after = [&](std::uint32_t actor, std::uint32_t delta) {
        memory.store16(actor + 0x2e4, 80);
        memory.store16(actor + 0x41e, 100);
        ctx.gpr[4] = actor;
        ctx.gpr[5] = delta;
        apply(rt, ctx);
        return memory.load16(actor + 0x2e4);
    };
    MHF_CHECK(health_after(local, 0xfffffff6u) == 70);
    debug::invincible = true;
    MHF_CHECK(health_after(local, 0xfff6u) == 80);
    MHF_CHECK(health_after(local, 10) == 90);
    MHF_CHECK(health_after(other, 0xfffffff6u) == 70);
    debug::invincible = false;
    MHF_CHECK(health_after(local, 0xfff6u) == 70);
    debug::damage_percent = 50;
    MHF_CHECK(health_after(local, 0xfff6u) == 75);
    MHF_CHECK(health_after(local, 0xfffffffdu) == 78); // 1.5 HP rounds to two.
    MHF_CHECK(health_after(local, 10) == 90);
    MHF_CHECK(health_after(other, 0xfff6u) == 70);
    debug::damage_percent = 25;
    MHF_CHECK(health_after(local, 0xffffu) == 79);
    debug::damage_percent = 200;
    MHF_CHECK(health_after(local, 0xfffffff6u) == 60);
    ctx.gpr[4] = local;
    ctx.gpr[5] = 0x8000;
    debug::on_health_delta(rt, ctx);
    MHF_CHECK(ctx.gpr[5] == 0xffff8000u);
    debug::invincible = true;
    MHF_CHECK(health_after(local, 0xfff6u) == 80);
    debug::invincible = false;
    MHF_CHECK(health_after(local, 0xfff6u) == 60);
    return mhf::test::finish("FUComplete native HP delta");
}
