#include "progress_xrefs.hpp"
#include "check.hpp"

using namespace mhf::mhfu::research;

int main() {
    // All values are synthetic instructions and addresses.
    MHF_CHECK(direct_jump_target(0x08804000u, 0x0e201000u) == 0x08804000u);
    MHF_CHECK(direct_jump_target(0x0ffffffcu, 0x08000001u) == 0x10000004u);
    MHF_CHECK(!direct_jump_target(0x08804000u, 0x03e00008u));
    MHF_CHECK(adjacent_address(0x3c08089au, 0x25088000u) == 0x08998000u);
    MHF_CHECK(adjacent_address(0x3c08089au, 0x35088000u) == 0x089a8000u);
    MHF_CHECK(adjacent_address(0x3c08089au, 0x25090004u) == 0x089a0004u);
    MHF_CHECK(!adjacent_address(0x3c08089au, 0x25288000u)); // wrong source
    MHF_CHECK(!adjacent_address(0x3c00089au, 0x24088000u)); // zero register
    MHF_CHECK(!adjacent_address(0x3c08089au, 0x25008000u)); // discarded result
    MHF_CHECK(!adjacent_address(0x3c08089au, 0x8d088000u)); // memory access, not address pair
    // Synthetic direct pointer-slot accesses, including sign extension.
    const auto load = adjacent_memory_reference(0x3c08089au, 0x8d098000u);
    MHF_CHECK(load && load->address == 0x08998000u && !load->store);
    const auto store = adjacent_memory_reference(0x3c08089au, 0xad090004u);
    MHF_CHECK(store && store->address == 0x089a0004u && store->store);
    const auto zero = adjacent_memory_reference(0x3c08089au, 0xa1008000u);
    MHF_CHECK(zero && zero->address == 0x08998000u && zero->store);
    MHF_CHECK(!adjacent_memory_reference(0x3c08089au, 0x8d288000u));
    MHF_CHECK(!adjacent_memory_reference(0x3c00089au, 0x8c098000u));
    MHF_CHECK(!adjacent_memory_reference(0x3c08089au, 0x25088000u));
    MHF_CHECK(!adjacent_memory_reference(0x3c08089au, 0xc5098000u));
    // A module token must be usable as an exact manifest name in prepare.py.
    MHF_CHECK(valid_overlay_module_name("synthetic_01.ovl", "synthetic_01.ovl"));
    MHF_CHECK(valid_overlay_module_name("Synthetic-2.ovl", "Synthetic-2.ovl"));
    MHF_CHECK(!valid_overlay_module_name("renamed.ovl", "synthetic_01.ovl"));
    for (const std::string_view bad : {"", ".ovl", "../test.ovl", "sub/test.ovl", "sub\\test.ovl",
                                       "space name.ovl", "line\nname.ovl", "test=1.ovl", "test.bin"})
        MHF_CHECK(!valid_overlay_module_name(bad, bad));
    return mhf::test::finish("test_mhfu_progress_xrefs");
}
