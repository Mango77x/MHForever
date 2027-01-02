// The fonts are found from any working directory: next to the program, and in a macOS application in its Resources.
#include "mhf/psp/runtime.hpp"
#include "check.hpp"

#include <cstdlib>
#include <filesystem>
#include <string>

namespace fs = std::filesystem;

int main(int argc, char **argv) {
    std::error_code ec;
    const fs::path self = fs::canonical(argv[0], ec);
    MHF_CHECK(!ec);
    const fs::path work = fs::temp_directory_path() / ("mhf_font_directory_" + std::to_string(argc) + "_" + self.parent_path().filename().string());
    fs::create_directories(work);
    fs::current_path(work); // holds no "fonts"
    {
        mhf::psp::Runtime rt{mhf::psp::RuntimeOptions{}};
        const fs::path found = rt.options().font_directory;
        MHF_CHECK(found.is_absolute() && found.filename() == "fonts");
        MHF_CHECK(fs::equivalent(found.parent_path(), argc > 1 ? fs::path(argv[1]) : self.parent_path(), ec));
    }
#if defined(__APPLE__)
    if (argc == 1) { // this same program inside an application
        const fs::path contents = fs::canonical(work) / "Test app.app" / "Contents";
        fs::create_directories(contents / "MacOS");
        fs::create_directories(contents / "Resources");
        const fs::path inside = contents / "MacOS" / "test";
        fs::copy_file(self, inside, fs::copy_options::overwrite_existing);
        MHF_CHECK(std::system(("'" + inside.string() + "' '" + (contents / "Resources").string() + "'").c_str()) == 0);
    }
#endif
    fs::current_path(self.parent_path());
    fs::remove_all(work, ec);
    return mhf::test::finish("font_directory");
}
