#include "install/executable_preparation.hpp"

#include "hash.hpp"

namespace mhf::launcher::install {

std::string sha1_hex(const Bytes &data) {
    Sha1 sha;
    if (!data.empty()) sha.update(data.data(), data.size());
    const auto digest = sha.finish();
    return to_hex(digest.data(), digest.size());
}

PrepareResult prepare_executable(const Bytes &encrypted, const ExecutableIdentity &identity, const Decryptor &decrypt) {
    PrepareResult result;
    if (!identity.known()) {
        result.status = PrepareStatus::UnknownRelease;
        return result;
    }
    const std::string encrypted_sha1 = sha1_hex(encrypted);
    const bool resigned = !identity.resigned_encrypted_sha1.empty() && encrypted_sha1 == identity.resigned_encrypted_sha1;
    if (encrypted.size() != identity.encrypted_size || (!resigned && encrypted_sha1 != identity.encrypted_sha1)) {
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
    const std::string &wanted = resigned ? identity.resigned_executable_sha1 : identity.executable_sha1;
    if (plain->size() != identity.executable_size || sha1_hex(*plain) != wanted) {
        result.status = PrepareStatus::ResultMismatch;
        return result;
    }
    result.status = PrepareStatus::Ok;
    result.executable = std::move(*plain);
    return result;
}

} // namespace mhf::launcher::install
