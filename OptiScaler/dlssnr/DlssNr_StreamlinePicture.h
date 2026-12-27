#pragma once
#include <d3d12.h>
#include <dxgi1_4.h>
#include <wrl/client.h>
#include <atomic>

namespace DlssNr::StreamlinePicture
{
// Publish only while the native plugin consumes the edited application picture. Its NGX call
// can be on another thread. Never wait for another Present, or keep a swapchain reference.
class EditedPresent
{
    inline static std::atomic<IUnknown*> current { nullptr };
    bool published = false;

  public:
    EditedPresent() = default;
    EditedPresent(const EditedPresent&) = delete;
    EditedPresent& operator=(const EditedPresent&) = delete;
    void Publish(IUnknown* identity)
    {
        IUnknown* empty = nullptr;
        if (identity && !published)
            published = current.compare_exchange_strong(empty, identity);
    }
    ~EditedPresent()
    {
        if (published)
            current.store(nullptr);
    }
    static IUnknown* Current() { return current.load(); }
};

// The game's HUD-less texture predates NR. Comparing it to the edited backbuffer can
// classify moving scene detail as UI. Use the backbuffer alone for this evaluation,
// leaving the game's explicit UI, depth, motion and subsequent uses of its block intact.
template <class Parameters, class Identity, class Result>
class ScopedHudless
{
    Parameters* params;
    ID3D12Resource* saved = nullptr;

  public:
    ScopedHudless(Parameters* block, Identity identity, Result success) : params(block)
    {
        auto* edited = EditedPresent::Current();
        if (!edited || !params)
            return;
        ID3D12Resource *back = nullptr, *hudless = nullptr;
        if (params->Get("DLSSG.Backbuffer", &back) != success || !back || identity(back) != edited ||
            params->Get("DLSSG.HUDLess", &hudless) != success || !hudless || identity(hudless) == edited)
            return;
        saved = hudless;
        params->Set("DLSSG.HUDLess", static_cast<ID3D12Resource*>(nullptr));
    }
    ScopedHudless(const ScopedHudless&) = delete;
    ScopedHudless& operator=(const ScopedHudless&) = delete;
    ~ScopedHudless()
    {
        if (saved)
            params->Set("DLSSG.HUDLess", saved);
    }
    bool Active() const { return saved != nullptr; }
};

// Streamline's before-hook ABI (sl.api/internal.h). These access the app-facing FG buffers.
using GetIndex = UINT (*)(IDXGISwapChain*, bool&);
using GetBuffer = HRESULT (*)(IDXGISwapChain*, UINT, REFIID, void**, bool&);
inline constexpr GUID renderQueueKey = {
    0xc1eb6f13, 0x550c, 0x46ab, { 0xa8, 0x29, 0xf8, 0x72, 0x12, 0x69, 0x3a, 0xb1 }
};

inline constexpr GUID localRenderQueueKey = {
    0x2eb7837a, 0xa126, 0x4d10, { 0x9e, 0xf5, 0xc2, 0xf1, 0x4b, 0x41, 0x71, 0x7a }
};

inline Microsoft::WRL::ComPtr<ID3D12Resource> Read(IDXGISwapChain* swapchain, GetIndex indexHook, GetBuffer bufferHook)
{
    Microsoft::WRL::ComPtr<ID3D12Resource> picture;
    if (!swapchain || !indexHook || !bufferHook)
        return picture;
    bool handled = false;
    const UINT index = indexHook(swapchain, handled);
    if (!handled)
        return picture;
    handled = false;
    if (FAILED(bufferHook(swapchain, index, IID_PPV_ARGS(&picture), handled)) || !handled)
        picture.Reset();
    return picture; // Never substitute the asynchronous display buffer when the plugin declines.
}

inline Microsoft::WRL::ComPtr<ID3D12CommandQueue> RenderQueue(IDXGISwapChain* swapchain, bool local = false)
{
    Microsoft::WRL::ComPtr<ID3D12CommandQueue> queue;
    UINT size = sizeof(ID3D12CommandQueue*);
    if (swapchain &&
        FAILED(swapchain->GetPrivateData(local ? localRenderQueueKey : renderQueueKey, &size, queue.GetAddressOf())))
        queue.Reset();
    return queue;
}
using GetFunction = void* (*) (const char*);
// Only supported app-facing hooks own a chain. Native-input/lower presents must not edit it again.
bool Owns(IDXGISwapChain* swapchain);
bool NativeFgRunning();
// Lock-free registration availability for evaluate, which already holds the NR mutex.
bool PauseEvaluation();
void* Wrap(const char* name, GetFunction getFunction, bool local = false);
} // namespace DlssNr::StreamlinePicture
