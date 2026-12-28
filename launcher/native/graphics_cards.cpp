#include "graphics_cards.hpp"

#include <algorithm>
#include <cstdlib>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#endif

namespace mhf::launcher::graphics {

namespace fs = std::filesystem;

namespace {

constexpr std::string_view kKey = "GpuPreference=";

std::vector<std::string> split(std::string_view text, char at) {
    std::vector<std::string> out;
    while (!text.empty()) {
        const std::size_t end = std::min(text.find(at), text.size());
        if (end > 0) out.emplace_back(text.substr(0, end));
        text.remove_prefix(std::min(end + 1, text.size()));
    }
    return out;
}

#if defined(_WIN32)
constexpr const wchar_t *kPreferences = L"Software\\Microsoft\\DirectX\\UserGpuPreferences";

std::string narrow(const wchar_t *text) {
    const int size = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
    if (size <= 1) return {};
    std::string out(static_cast<std::size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text, -1, out.data(), size, nullptr, nullptr);
    out.resize(static_cast<std::size_t>(size) - 1);
    return out;
}

std::vector<std::string> ask_windows() {
    using Microsoft::WRL::ComPtr;
    std::vector<std::string> out;
    const HMODULE dxgi = LoadLibraryExW(L"dxgi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (dxgi == nullptr) return out;
    const auto create = reinterpret_cast<decltype(&CreateDXGIFactory1)>(reinterpret_cast<void *>(GetProcAddress(dxgi, "CreateDXGIFactory1")));
    ComPtr<IDXGIFactory6> factory; // Windows 10 1803: the one whose settings have a choice for each program
    if (create == nullptr || FAILED(create(__uuidof(IDXGIFactory6), reinterpret_cast<void **>(factory.GetAddressOf())))) return out;
    for (UINT i = 0; i < 16; ++i) {
        ComPtr<IDXGIAdapter1> adapter;
        if (FAILED(factory->EnumAdapterByGpuPreference(i, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, __uuidof(IDXGIAdapter1),
                                                       reinterpret_cast<void **>(adapter.GetAddressOf())))) break;
        DXGI_ADAPTER_DESC1 about{};
        if (FAILED(adapter->GetDesc1(&about)) || (about.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0 || about.VendorId == 0x1414) continue; // Microsoft's own
        const std::string name = narrow(about.Description);
        if (!name.empty() && std::find(out.begin(), out.end(), name) == out.end()) out.push_back(name);
    }
    return out;
}

std::wstring kept_for(const std::wstring &program) {
    DWORD size = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, kPreferences, program.c_str(), RRF_RT_REG_SZ, nullptr, nullptr, &size) != ERROR_SUCCESS) return {};
    std::wstring text(size / sizeof(wchar_t) + 1, L'\0');
    size = static_cast<DWORD>(text.size() * sizeof(wchar_t));
    if (RegGetValueW(HKEY_CURRENT_USER, kPreferences, program.c_str(), RRF_RT_REG_SZ, nullptr, text.data(), &size) != ERROR_SUCCESS) return {};
    text.resize(wcslen(text.c_str()));
    return text;
}

bool keep_for(const std::wstring &program, const std::string &text) { // plain ASCII, as Windows writes it
    if (text.empty()) {
        const LSTATUS gone = RegDeleteKeyValueW(HKEY_CURRENT_USER, kPreferences, program.c_str());
        return gone == ERROR_SUCCESS || gone == ERROR_FILE_NOT_FOUND;
    }
    const std::wstring wide(text.begin(), text.end());
    return RegSetKeyValueW(HKEY_CURRENT_USER, kPreferences, program.c_str(), REG_SZ, wide.c_str(),
                           static_cast<DWORD>((wide.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
}

// The path as Windows' settings write it.
std::wstring value_name(const fs::path &program) {
    std::error_code ec;
    const fs::path whole = fs::absolute(program, ec);
    return (ec ? program : whole).lexically_normal().make_preferred().wstring();
}

// Empty when it is not plain ASCII, which Windows never writes: then nothing of it is touched.
std::string ascii(const std::wstring &text) {
    std::string out;
    for (const wchar_t c : text) {
        if (c >= 0x80) return {};
        out.push_back(static_cast<char>(c));
    }
    return out;
}
#endif

} // namespace

const std::vector<std::string> &cards() {
    static const std::vector<std::string> found = [] {
        if (const char *stand_in = std::getenv("MHF_GRAPHICS_CARDS")) return split(stand_in, '|');
#if defined(_WIN32)
        return ask_windows();
#else
        return std::vector<std::string>{};
#endif
    }();
    return found;
}

std::string with_choice(std::string_view kept, std::string_view choice) {
    std::string out;
    for (const std::string &part : split(kept, ';')) {
        // A card chosen by its name (Windows 11) goes with the preference it belongs to.
        if (!part.starts_with(kKey) && !part.starts_with("SpecificAdapter=")) out += part + ";";
    }
    if (choice == "high") out += std::string(kKey) + "2;";
    if (choice == "low") out += std::string(kKey) + "1;";
    return out;
}

std::string choice_in(std::string_view kept) {
    for (const std::string &part : split(kept, ';')) {
        if (part == std::string(kKey) + "2") return "high";
        if (part == std::string(kKey) + "1") return "low";
    }
    return "auto";
}

bool apply([[maybe_unused]] const fs::path &program, std::string_view choice) {
    if (choice != "high" && choice != "low") return true;
#if defined(_WIN32)
    const std::wstring name = value_name(program), before = kept_for(name);
    const std::string kept = ascii(before);
    if (kept.empty() && !before.empty()) return false;
    if (choice_in(kept) == choice) return true;
    return keep_for(name, with_choice(kept, choice));
#else
    return true;
#endif
}

void take_back([[maybe_unused]] const fs::path &folder, std::string_view before) {
    if (before != "high" && before != "low") return;
#if defined(_WIN32)
    std::error_code ec;
    for (const auto &entry : fs::directory_iterator(folder, ec)) {
        if (entry.path().extension() != L".exe") continue;
        const std::wstring name = value_name(entry.path());
        const std::string kept = ascii(kept_for(name));
        if (!kept.empty() && choice_in(kept) == before) keep_for(name, with_choice(kept, "auto"));
    }
#endif
}

std::string card_in_log(std::string_view log, const std::vector<std::string> &known) {
    for (const std::string &line : split(log, '\n')) {
        const bool names = line.starts_with("[gl] ") || line.starts_with("OpenGL: ") || line.starts_with("[vulkan] device: ");
        if (!names) continue;
        const std::string *longest = nullptr; // "RTX 4060" is in "RTX 4060 Ti" too
        for (const std::string &card : known) {
            if (line.find(card) != std::string::npos && (longest == nullptr || card.size() > longest->size())) longest = &card;
        }
        if (longest != nullptr) return *longest;
    }
    return {};
}

} // namespace mhf::launcher::graphics
