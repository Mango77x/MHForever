#include "dx_window.hpp"

#if !defined(_WIN32)

namespace mhf::psp {
std::unique_ptr<DxWindow> DxWindow::open(SDL_Window *) { return nullptr; }
} // namespace mhf::psp

#else

#include <SDL3/SDL.h>
#include <SDL3/SDL_opengl.h>

#define NOMINMAX
#include <d3d11.h>
#include <dxgi1_3.h>
#include <windows.h>
#include <wrl/client.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace mhf::psp {

namespace {

using Microsoft::WRL::ComPtr;

constexpr GLenum kWriteDiscard = 0x0002; // WGL_ACCESS_WRITE_DISCARD_NV
constexpr UINT kNvidia = 0x10DE;

struct Functions {
    HANDLE(WINAPI *DXOpenDevice)(void *);
    BOOL(WINAPI *DXCloseDevice)(HANDLE);
    HANDLE(WINAPI *DXRegisterObject)(HANDLE, void *, GLuint, GLenum, GLenum);
    BOOL(WINAPI *DXUnregisterObject)(HANDLE, HANDLE);
    BOOL(WINAPI *DXLockObjects)(HANDLE, GLint, HANDLE *);
    BOOL(WINAPI *DXUnlockObjects)(HANDLE, GLint, HANDLE *);
    PFNGLGENFRAMEBUFFERSPROC GenFramebuffers;
    PFNGLDELETEFRAMEBUFFERSPROC DeleteFramebuffers;
    PFNGLBINDFRAMEBUFFERPROC BindFramebuffer;
    PFNGLFRAMEBUFFERTEXTURE2DPROC FramebufferTexture2D;
    PFNGLCHECKFRAMEBUFFERSTATUSPROC CheckFramebufferStatus;
    PFNGLBLITFRAMEBUFFERPROC BlitFramebuffer;
    void(APIENTRY *GenTextures)(GLsizei, GLuint *);
    void(APIENTRY *DeleteTextures)(GLsizei, const GLuint *);
    void(APIENTRY *BindTexture)(GLenum, GLuint);
    void(APIENTRY *TexImage2D)(GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *);
    void(APIENTRY *TexParameteri)(GLenum, GLenum, GLint);
    void(APIENTRY *Disable)(GLenum);
    const GLubyte *(APIENTRY *GetString)(GLenum);

    bool load() {
        bool ok = true;
        const auto get = [&ok](auto &to, const char *name) {
            to = reinterpret_cast<std::remove_reference_t<decltype(to)>>(SDL_GL_GetProcAddress(name));
            ok = ok && to != nullptr;
        };
        get(DXOpenDevice, "wglDXOpenDeviceNV");
        get(DXCloseDevice, "wglDXCloseDeviceNV");
        get(DXRegisterObject, "wglDXRegisterObjectNV");
        get(DXUnregisterObject, "wglDXUnregisterObjectNV");
        get(DXLockObjects, "wglDXLockObjectsNV");
        get(DXUnlockObjects, "wglDXUnlockObjectsNV");
        get(GenFramebuffers, "glGenFramebuffers");
        get(DeleteFramebuffers, "glDeleteFramebuffers");
        get(BindFramebuffer, "glBindFramebuffer");
        get(FramebufferTexture2D, "glFramebufferTexture2D");
        get(CheckFramebufferStatus, "glCheckFramebufferStatus");
        get(BlitFramebuffer, "glBlitFramebuffer");
        get(GenTextures, "glGenTextures");
        get(DeleteTextures, "glDeleteTextures");
        get(BindTexture, "glBindTexture");
        get(TexImage2D, "glTexImage2D");
        get(TexParameteri, "glTexParameteri");
        get(Disable, "glDisable");
        get(GetString, "glGetString");
        return ok;
    }
};

class Window final : public DxWindow {
public:
    ~Window() override {
        drop_targets();
        if (interop_ != nullptr) gl_.DXCloseDevice(interop_);
    }

    bool start(SDL_Window *window) {
        hwnd_ = static_cast<HWND>(SDL_GetPointerProperty(SDL_GetWindowProperties(window), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr));
        if (hwnd_ == nullptr || !gl_.load()) return false;
        const auto *vendor = reinterpret_cast<const char *>(gl_.GetString(GL_VENDOR));
        if (vendor == nullptr || std::strstr(vendor, "NVIDIA") == nullptr) return false; // the one it has been tested with
        const HMODULE d3d11 = LoadLibraryExW(L"d3d11.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        const HMODULE dxgi = LoadLibraryExW(L"dxgi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (d3d11 == nullptr || dxgi == nullptr) return false;
        const auto create_factory = reinterpret_cast<decltype(&CreateDXGIFactory1)>(reinterpret_cast<void *>(GetProcAddress(dxgi, "CreateDXGIFactory1")));
        const auto create_device = reinterpret_cast<PFN_D3D11_CREATE_DEVICE>(reinterpret_cast<void *>(GetProcAddress(d3d11, "D3D11CreateDevice")));
        if (create_factory == nullptr || create_device == nullptr) return false;
        if (FAILED(create_factory(__uuidof(IDXGIFactory2), reinterpret_cast<void **>(factory_.GetAddressOf())))) return false;
        // The GPU OpenGL runs on, which on a laptop with two need not be the first.
        ComPtr<IDXGIAdapter1> adapter;
        for (UINT i = 0;; ++i) {
            adapter.Reset();
            DXGI_ADAPTER_DESC1 about{};
            if (FAILED(factory_->EnumAdapters1(i, adapter.GetAddressOf()))) return false;
            if (SUCCEEDED(adapter->GetDesc1(&about)) && about.VendorId == kNvidia) break;
        }
        if (FAILED(create_device(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
                                 D3D11_SDK_VERSION, device_.GetAddressOf(), nullptr, context_.GetAddressOf()))) return false;
        interop_ = gl_.DXOpenDevice(device_.Get());
        return interop_ != nullptr;
    }

    unsigned begin(int width, int height) override {
        if (failed_) return 0;
        if ((width != width_ || height != height_) && !resize(width, height)) {
            failed_ = true;
            return 0;
        }
        return picture_fbo_;
    }

    bool present() override {
        if (failed_) return false;
        // Direct3D has its first row at the top.
        if (!gl_.DXLockObjects(interop_, 1, &shared_)) return fail("the lock");
        gl_.Disable(GL_SCISSOR_TEST);
        gl_.BindFramebuffer(GL_READ_FRAMEBUFFER, picture_fbo_);
        gl_.BindFramebuffer(GL_DRAW_FRAMEBUFFER, shared_fbo_);
        gl_.BlitFramebuffer(0, 0, width_, height_, 0, height_, width_, 0, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        gl_.BindFramebuffer(GL_FRAMEBUFFER, picture_fbo_);
        if (!gl_.DXUnlockObjects(interop_, 1, &shared_)) return fail("the unlock");
        ComPtr<ID3D11Texture2D> back;
        if (FAILED(chain_->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void **>(back.GetAddressOf())))) return fail("the back buffer");
        context_->CopyResource(back.Get(), texture_.Get());
        const HRESULT shown = chain_->Present(0, 0); // the desktop takes the latest there is: no tearing, no wait
        if (FAILED(shown)) return fail("showing a picture", shown);
        return true;
    }

private:
    bool fail(const char *what, HRESULT why = S_OK) {
        std::fprintf(stderr, "[gl] DXGI: %s failed (%08lX)\n", what, static_cast<unsigned long>(why));
        failed_ = true;
        return false;
    }

    void drop_targets() {
        if (shared_ != nullptr) gl_.DXUnregisterObject(interop_, shared_);
        shared_ = nullptr;
        if (shared_fbo_ != 0) gl_.DeleteFramebuffers(1, &shared_fbo_);
        if (picture_fbo_ != 0) gl_.DeleteFramebuffers(1, &picture_fbo_);
        if (shared_name_ != 0) gl_.DeleteTextures(1, &shared_name_);
        if (picture_ != 0) gl_.DeleteTextures(1, &picture_);
        shared_fbo_ = picture_fbo_ = shared_name_ = picture_ = 0;
        texture_.Reset();
    }

    bool resize(int width, int height) {
        drop_targets();
        width_ = width;
        height_ = height;
        const auto w = static_cast<UINT>(width), h = static_cast<UINT>(height);
        if (chain_ == nullptr) {
            DXGI_SWAP_CHAIN_DESC1 desc{};
            desc.Width = w;
            desc.Height = h;
            desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            desc.SampleDesc.Count = 1;
            desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
            desc.BufferCount = 3;
            desc.Scaling = DXGI_SCALING_STRETCH;
            desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
            desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
            const HRESULT made = factory_->CreateSwapChainForHwnd(device_.Get(), hwnd_, &desc, nullptr, nullptr, chain_.GetAddressOf());
            if (FAILED(made)) return fail("the swap chain", made);
            factory_->MakeWindowAssociation(hwnd_, DXGI_MWA_NO_ALT_ENTER | DXGI_MWA_NO_WINDOW_CHANGES);
        } else {
            context_->ClearState();
            context_->Flush();
            const HRESULT done = chain_->ResizeBuffers(0, w, h, DXGI_FORMAT_UNKNOWN, 0);
            if (FAILED(done)) return fail("the new size", done);
        }
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = w;
        desc.Height = h;
        desc.MipLevels = desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        if (const HRESULT made = device_->CreateTexture2D(&desc, nullptr, texture_.GetAddressOf()); FAILED(made)) return fail("the texture", made);
        gl_.GenTextures(1, &shared_name_);
        shared_ = gl_.DXRegisterObject(interop_, texture_.Get(), shared_name_, GL_TEXTURE_2D, kWriteDiscard);
        if (shared_ == nullptr) return fail("sharing the texture");
        gl_.GenFramebuffers(1, &shared_fbo_);
        if (!gl_.DXLockObjects(interop_, 1, &shared_)) return fail("the lock");
        gl_.BindFramebuffer(GL_FRAMEBUFFER, shared_fbo_);
        gl_.FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, shared_name_, 0);
        const bool whole = gl_.CheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
        gl_.DXUnlockObjects(interop_, 1, &shared_);
        gl_.GenTextures(1, &picture_);
        gl_.BindTexture(GL_TEXTURE_2D, picture_);
        gl_.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        gl_.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
        gl_.GenFramebuffers(1, &picture_fbo_);
        gl_.BindFramebuffer(GL_FRAMEBUFFER, picture_fbo_);
        gl_.FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, picture_, 0);
        if (!whole || gl_.CheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) return fail("the framebuffer");
        return true;
    }

    Functions gl_{};
    HWND hwnd_{};
    ComPtr<IDXGIFactory2> factory_;
    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11DeviceContext> context_;
    ComPtr<IDXGISwapChain1> chain_;
    ComPtr<ID3D11Texture2D> texture_; // what OpenGL and Direct3D share
    HANDLE interop_{}, shared_{};
    GLuint shared_name_{}, shared_fbo_{}, picture_{}, picture_fbo_{};
    int width_{}, height_{};
    bool failed_{};
};

} // namespace

std::unique_ptr<DxWindow> DxWindow::open(SDL_Window *window) {
    if (const char *v = std::getenv("MHF_DXGI"); v != nullptr && v[0] == '0') return nullptr;
    auto made = std::make_unique<Window>();
    if (!made->start(window)) return nullptr;
    std::fprintf(stderr, "[gl] pictures go to the window through DXGI\n");
    return made;
}

} // namespace mhf::psp

#endif
