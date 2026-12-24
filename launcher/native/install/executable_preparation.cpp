#include "install/executable_preparation.hpp"

#include "hash.hpp"

#include <algorithm>

namespace mhf::launcher::install {

std::string sha1_hex(const Bytes &data) {
    Sha1 sha;
    if (!data.empty()) sha.update(data.data(), data.size());
    const auto digest = sha.finish();
    return to_hex(digest.data(), digest.size());
}

namespace {

// The executable of a recorded file other than the release's own: another print's, or the plain ELF. Nothing when the
// file is not one of those, or does not hold the same program.
std::optional<Bytes> same_program(const Bytes &on_disc, const std::string &sha1, const ExecutableIdentity &identity, const Decryptor &decrypt) {
    if (identity.elf_size == 0 || identity.elf_size > identity.executable_size) return std::nullopt;
    std::optional<Bytes> executable;
    if (on_disc.size() == identity.elf_size && sha1 == identity.elf_sha1) {
        executable = on_disc;
    } else {
        const bool listed = std::any_of(identity.other_prints.begin(), identity.other_prints.end(),
                                        [&](const FileIdentity &f) { return f.size == on_disc.size() && f.sha1 == sha1; });
        if (listed && decrypt) executable = decrypt(on_disc);
    }
    if (!executable || executable->size() < identity.elf_size) return std::nullopt;
    executable->resize(static_cast<std::size_t>(identity.elf_size));
    if (sha1_hex(*executable) != identity.elf_sha1) return std::nullopt;
    // The size every reader of this file expects; what follows the ELF is a signature, which nothing here uses.
    executable->resize(static_cast<std::size_t>(identity.executable_size));
    return executable;
}

} // namespace

PrepareResult prepare_executable(const Bytes &encrypted, const ExecutableIdentity &identity, const Decryptor &decrypt) {
    PrepareResult result;
    if (!identity.known()) {
        result.status = PrepareStatus::UnknownRelease;
        return result;
    }
    if (const std::string sha1 = sha1_hex(encrypted); encrypted.size() != identity.encrypted_size || sha1 != identity.encrypted_sha1) {
        if (auto executable = same_program(encrypted, sha1, identity, decrypt)) {
            result.status = PrepareStatus::Ok;
            result.executable = std::move(*executable);
            return result;
        }
        result.status = PrepareStatus::EncryptedMismatch;
        return result;
    }
    if (identity.encrypted_size == identity.executable_size && identity.encrypted_sha1 == identity.executable_sha1) {
        // Patched editions (FUComplete) ship the executable already plain: it is the one the code was generated from.
        result.status = PrepareStatus::Ok;
        result.executable = encrypted;
        return result;
    }
    if (!decrypt) {
        result.status = PrepareStatus::DecryptorUnavailable;
        return result;
    }
    auto plain = decrypt(encrypted);
    if (!plain) {
        result.status = PrepareStatus::DecryptFailed;
        return result;
    }
    if (plain->size() != identity.executable_size || sha1_hex(*plain) != identity.executable_sha1) {
        result.status = PrepareStatus::ResultMismatch;
        return result;
    }
    result.status = PrepareStatus::Ok;
    result.executable = std::move(*plain);
    return result;
}

} // namespace mhf::launcher::install
