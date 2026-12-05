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
    return mhf::test::finish("test_mhfu_progress_xrefs");
}
