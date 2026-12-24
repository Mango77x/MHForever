// The 3DS renderer's shaders as desktop OpenGL and OpenGL ES (Android) compile them (pica_gl_shaders.hpp). Run alone it
// checks the rewriting for OpenGL ES; with --dump <folder> it writes every program's two stages both ways, for the PSP
// renderer's check_gl_shaders_glslang.cmake to compile and link with glslangValidator.

#include "../gpu/pica_gl_shaders.hpp"

#include "check.hpp"

#include <filesystem>
#include <fstream>
#include <string>

namespace {

struct Program {
    std::string name, vertex, fragment;
};

bool write(const std::filesystem::path& path, const std::string& text) {
    std::ofstream out(path, std::ios::binary);
    out << text;
    return static_cast<bool>(out);
}

} // namespace

int main(int argc, char** argv) {
    namespace shaders = mhf::ctr::gl_shaders;
    const Program programs[] = {
        {"scene", shaders::kVertex, shaders::kFragment},
        {"present", shaders::kPresentVertex, shaders::kPresentFragment},
        {"overlay", shaders::kPresentVertex, shaders::kOverlayFragment},
    };
    if (argc == 3 && std::string(argv[1]) == "--dump") {
        const std::filesystem::path folder = argv[2];
        std::filesystem::create_directories(folder);
        bool ok = true;
        for (const auto& p : programs) {
            ok = write(folder / (p.name + ".desktop.vert"), p.vertex) && ok;
            ok = write(folder / (p.name + ".desktop.frag"), p.fragment) && ok;
            ok = write(folder / (p.name + ".es.vert"), shaders::stage_es(p.vertex)) && ok;
            ok = write(folder / (p.name + ".es.frag"), shaders::stage_es(p.fragment)) && ok;
        }
        return ok ? 0 : 1;
    }

    for (const auto& p : programs) {
        for (const std::string* stage : {&p.vertex, &p.fragment}) {
            const std::string first = "#version 330 core";
            MHF_CHECK(stage->rfind(first + "\n", 0) == 0); // every stage is written for GLSL 3.30
            const std::string es = shaders::stage_es(*stage);
            MHF_CHECK(es.rfind("#version 300 es\n", 0) == 0);
            MHF_CHECK(es.find("#version 330") == std::string::npos);
            const std::string rest = stage->substr(first.size()); // and the rest follows unchanged
            MHF_CHECK(es.size() >= rest.size() && es.compare(es.size() - rest.size(), rest.size(), rest) == 0);
        }
    }
    return mhf::test::finish("test_ctr_gl_shaders");
}
