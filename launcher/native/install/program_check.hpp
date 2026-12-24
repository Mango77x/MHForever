#pragma once

// Whether a copy's disc image holds the program MHForever recompiled (docs/07-launcher-ux.md, "Checking a copy"): its
// executable and the code overlays inside DATA.BIN. Nothing else on the disc is compared, because the recompiled code
// reads everything else as it is: images of one game differ in many honest ways (the UMD and the PlayStation Store
// release, padding, dates, a fan translation, replaced pictures) without a difference in the program.

#include "install/executable_preparation.hpp"
#include "launcher.hpp"

#include <filesystem>
#include <string>

namespace mhf::psp {
class IsoImage;
}

namespace mhf::launcher::install {

// What launcher.json keeps for a copy ("verification") and the UI shows. The names are the ones written there.
inline constexpr const char *kCopyVerified = "verified";     // the program is the one MHForever was made for
inline constexpr const char *kCopyDifferent = "different";   // another version, or one somebody changed
inline constexpr const char *kCopyIncomplete = "incomplete"; // files are missing from the end of the image, or it cannot be read
inline constexpr const char *kCopyUnchecked = "unverified";  // not looked at yet (older launchers wrote it for any unknown image)

// Checks a PSP or PS2 disc image; reads some 10 MB of it. kCopyUnchecked only when the image cannot be opened now (a drive
// that is not connected). With MHF_TRACE_COPY=1 the values it found go to stderr, as region.toml lists them.
std::string check_disc(const std::filesystem::path &image, const CatalogEntry &entry, const Decryptor &decrypt);

// The name of the program a PS2 disc boots, from its SYSTEM.CNF ("BOOT2 = cdrom0:\\SLPM_662.80;1" is "SLPM_662.80").
// Empty when the image is not a PS2 disc.
std::string ps2_boot_file(psp::IsoImage &image);

} // namespace mhf::launcher::install
