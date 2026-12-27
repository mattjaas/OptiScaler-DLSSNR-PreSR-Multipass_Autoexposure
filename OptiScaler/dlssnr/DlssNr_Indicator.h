#pragma once
#include <windows.h>
#include <atomic>
#include <cstring>
#include <utility>

namespace NrIndicator
{
// The game and Superior can share nvngx_dlss.dll. Identify calls by their owner.
enum class Owner : unsigned { None = 0, Model = 1, PrivateSr = 2 };
inline thread_local Owner active = Owner::None;
inline std::atomic<unsigned> observed { 0 };
inline std::atomic_bool available { false };
bool HideRequested();

struct Scope
{
    Owner previous = active;
    explicit Scope(Owner owner) { active = owner; }
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;
    ~Scope() { active = previous; }
};

template <Owner owner, class Function, class... Args>
decltype(auto) Call(Function fn, Args&&... args)
{
    Scope scope(HideRequested() ? owner : Owner::None);
    return fn(std::forward<Args>(args)...);
}

// Only change a successful DWORD read in the caller's own buffer.
inline void Filter(LSTATUS result, LPCWSTR name, const DWORD* type, LPBYTE data, const DWORD* bytes)
{
    if (active == Owner::None || result != ERROR_SUCCESS || !name || !data || !bytes ||
        *bytes != sizeof(DWORD) || (type && *type != REG_DWORD) || _wcsicmp(name, L"ShowDlssIndicator") != 0)
        return;
    const DWORD off = 0;
    std::memcpy(data, &off, sizeof(off));
    const unsigned bit = static_cast<unsigned>(active);
    if (!(observed.load(std::memory_order_relaxed) & bit))
        observed.fetch_or(bit, std::memory_order_relaxed);
}
} // namespace NrIndicator
