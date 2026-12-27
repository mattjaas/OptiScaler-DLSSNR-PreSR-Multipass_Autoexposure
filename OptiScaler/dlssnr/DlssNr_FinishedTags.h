#pragma once
#include <sl.h>
#include <algorithm>

namespace DlssNr::StreamlinePicture
{
// The game's HUD-less colour predates the Finished Picture edit. Remove that tag before
// sl.common can clone it. Forward a single batch with unchanged ordering and extension
// chains, including the original frame token and command list captured by submit.
template <class Enabled, class Submit, class Report>
sl::Result ForwardTags(const sl::ResourceTag* tags, uint32_t count, Enabled enabled, Submit submit, Report report)
{
    constexpr uint32_t capacity = 32;
    const auto hudless = [](const sl::ResourceTag& tag) {
        return tag.type == sl::kBufferTypeHUDLessColor && tag.resource && tag.resource->native;
    };
    if (!tags || !count || count > capacity || !std::any_of(tags, tags + count, hudless) || !enabled())
        return submit(tags);

    sl::ResourceTag copy[capacity];
    std::copy_n(tags, count, copy);
    for (uint32_t i = 0; i < count; ++i)
    {
        if (hudless(copy[i]))
        {
            copy[i].resource = nullptr;
            copy[i].lifecycle = sl::ResourceLifecycle::eValidUntilPresent;
        }
    }
    const auto result = submit(copy);
    report(result);
    return result;
}
} // namespace DlssNr::StreamlinePicture
