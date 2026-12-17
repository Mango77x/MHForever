// mhf_code_patch: a recompiled library as its difference from another one (code_patch.hpp). scripts/package_release.py
// runs it for the code of a game's update.
//
//   mhf_code_patch make <base library> <library> <patch>    writes the patch, not compressed
//   mhf_code_patch apply <base library> <patch> <library>   rebuilds the library, as the launcher does

#include "code_patch.hpp"

#include <cstdio>
#include <string>

int main(int argc, char** argv) {
    const std::string mode = argc == 5 ? argv[1] : "";
    if (mode != "make" && mode != "apply") {
        std::fprintf(stderr, "usage: mhf_code_patch make <base library> <library> <patch>\n"
                             "       mhf_code_patch apply <base library> <patch> <library>\n");
        return 2;
    }
    const std::string error = mode == "make" ? mhf::ctr::code_patch::make(argv[2], argv[3], argv[4])
                                             : mhf::ctr::code_patch::apply(argv[2], argv[3], argv[4]);
    if (!error.empty()) std::fprintf(stderr, "error: %s\n", error.c_str());
    return error.empty() ? 0 : 1;
}
