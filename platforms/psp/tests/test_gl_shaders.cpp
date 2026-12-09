// The PSP renderer's shaders as desktop OpenGL and OpenGL ES (Android) compile them (gl_shaders.hpp). Run alone it checks
// the rewriting for OpenGL ES; with --dump <folder> it writes every program's two stages both ways, for
// check_gl_shaders_glslang.cmake to compile and link with glslangValidator, so a shader that only desktop OpenGL takes
// is caught without an Android device.

#include "gl_shader_programs.hpp"

#include "check.hpp"

#include <filesystem>
#include <fstream>
#include <string>

namespace {

bool write(const std::filesystem::path &path, const std::string &text) {
    std::ofstream out(path, std::ios::binary);
    out << text;
    return static_cast<bool>(out);
}

} // namespace

int main(int argc, char **argv) {
    using mhf::psp::gl_shaders::gles_shader;
    const auto programs = mhf::psp::test::renderer_programs();
    if (argc == 3 && std::string(argv[1]) == "--dump") {
        const std::filesystem::path folder = argv[2];
        std::filesystem::create_directories(folder);
        bool ok = true;
        for (const auto &p : programs) {
            const std::string name = p.name;
            ok = write(folder / (name + ".desktop.vert"), p.vertex) && ok;
            ok = write(folder / (name + ".desktop.frag"), p.fragment) && ok;
            ok = write(folder / (name + ".es.vert"), gles_shader(p.vertex)) && ok;
            ok = write(folder / (name + ".es.frag"), gles_shader(p.fragment)) && ok;
        }
        return ok ? 0 : 1;
    }

    for (const auto &p : programs) {
        for (const std::string *stage : {&p.vertex, &p.fragment}) {
            MHF_CHECK(stage->rfind("#version 330 core\n", 0) == 0); // every stage is written for GLSL 3.30
            const std::string es = gles_shader(*stage);
            MHF_CHECK(es.rfind("#version 300 es\n", 0) == 0);
            MHF_CHECK(es.find("#version 330") == std::string::npos);
            // The rest of the stage follows unchanged.
            const std::string rest = stage->substr(std::string("#version 330 core").size());
            MHF_CHECK(es.size() >= rest.size() && es.compare(es.size() - rest.size(), rest.size(), rest) == 0);
        }
    }
    MHF_CHECK(gles_shader("#version 300 es\nvoid main() {}\n") == "#version 300 es\nvoid main() {}\n");
    return mhf::test::finish("test_gl_shaders");
}
