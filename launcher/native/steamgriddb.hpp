#pragma once

// Optional SteamGridDB artwork fetcher (BYOK): ranks static SFW covers (grids) and banners (heroes) and downloads
// the highest-rated image via system curl without exposing the user's API key on command lines, logs, or CDN requests.

#include "json.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mhf::launcher::steamgriddb {

constexpr std::size_t kMaxArtBytes = 2u * 1024u * 1024u;
constexpr std::size_t kMaxDownloadBytes = 16u * 1024u * 1024u;

enum class Kind {
    Cover,
    Banner,
};

enum class ErrorCode {
    None,
    MissingApiKey,
    MissingCurl,
    Unauthorized,
    RateLimited,
    NotFound,
    NetworkError,
    NoArtwork,
    InvalidImage,
};

struct Candidate {
    std::uint64_t id = 0;
    int score = 0;
    int upvotes = 0;
    int downvotes = 0;
    int width = 0;
    int height = 0;
    std::string language;
    std::string mime;
    std::string url;
};

struct FetchImageResult {
    std::vector<std::uint8_t> bytes;
    bool is_png = false;
    ErrorCode error_code = ErrorCode::None;
    std::string error;
};

const char *error_code_name(ErrorCode code);

// Trims leading/trailing ASCII whitespace and checks that the key is safe for a curl -K header line.
// Returns "" for empty/whitespace-only input, or std::nullopt when invalid characters or length > 128 are present.
std::optional<std::string> sanitize_api_key(std::string_view raw);

// Extracts the trailing `MHF_HTTP_STATUS:<digits>` marker written by curl -w, ignoring surrounding stderr noise.
std::optional<int> parse_http_status(std::string_view log_text);

// Filters and deterministically ranks static SFW artwork candidates from a SteamGridDB API v2 JSON response.
// Prefers `preferred_language` (e.g. "en" or "ja") when present, then score/upvotes, preserving SteamGridDB's API order on ties.
std::vector<Candidate> rank_candidates(const Json &api_response, Kind kind, bool allow_file_urls = false,
                                       std::string_view preferred_language = {});

// Validates downloaded PNG/JPEG bytes and, when larger than `max_bytes`, composites alpha over #0b0c10, downscales
// proportionally if larger than 1920px, and re-encodes to JPEG to fit within `max_bytes`.
// Returns {bytes, is_png} or std::nullopt on invalid/unencodable input.
std::optional<std::pair<std::vector<std::uint8_t>, bool>> prepare_image_bytes(
    const std::vector<std::uint8_t> &raw, std::size_t max_bytes = kMaxArtBytes);

// Builds curl CLI arguments for SteamGridDB API queries (-q first, -K config, -- before URL).
std::vector<std::string> build_api_curl_args(const std::string &url, const std::string &body_path,
                                             const std::string &cfg_path, bool allow_file_proto);

// Builds curl CLI arguments for CDN image downloads (-q first, never -K/Authorization, -- before URL).
std::vector<std::string> build_download_curl_args(const std::string &url, const std::string &img_path,
                                                  bool allow_file_proto);

// Fetches the highest-rated usable cover or banner for `steamgriddb_id` using the user's API key.
// Uses MHF_STEAMGRIDDB_URL (including file://) when set in the environment for offline tests.
// Falls back to `fallback_steamgriddb_id` when the primary game ID has no usable artwork for `kind`.
FetchImageResult fetch_best(std::uint32_t steamgriddb_id, Kind kind, const std::string &api_key,
                            const std::filesystem::path &work_dir, const std::atomic<bool> *cancel = nullptr,
                            std::string_view preferred_language = {}, std::uint32_t fallback_steamgriddb_id = 0);

} // namespace mhf::launcher::steamgriddb
