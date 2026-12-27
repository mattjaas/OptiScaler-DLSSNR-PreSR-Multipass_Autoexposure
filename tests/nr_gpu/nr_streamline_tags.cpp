#include "pch.h"
#include <dlssnr/DlssNr_FinishedTags.h>

int main()
{
    int handle = 0;
    sl::Resource resource(sl::ResourceType::eTex2d, &handle);
    sl::ResourceTag tags[] = {
        { &resource, sl::kBufferTypeDepth, sl::eOnlyValidNow },
        { &resource, sl::kBufferTypeHUDLessColor, sl::eOnlyValidNow },
        { &resource, sl::kBufferTypeMotionVectors, sl::eValidUntilPresent },
        { &resource, sl::kBufferTypeUIColorAndAlpha, sl::eValidUntilPresent },
        { &resource, sl::kBufferTypeHUDLessColor, sl::eValidUntilPresent },
    };
    tags[2].extent.width = 2560;
    tags[2].extent.height = 1440;
    auto verify = [&](const sl::ResourceTag* input, unsigned count, bool enabled, bool filter) {
        unsigned calls = 0, reports = 0;
        const auto result = DlssNr::StreamlinePicture::ForwardTags(
            input, count, [&] { return enabled; },
            [&](const sl::ResourceTag* batch) {
                ++calls;
                if ((batch != input) != filter)
                    throw std::runtime_error("Wrong tag forwarding path");
                if (filter)
                {
                    for (unsigned i = 0; i < count; ++i)
                    {
                        const bool removed = i == 1 || i == 4;
                        if (batch[i].resource != (removed ? nullptr : &resource) || batch[i].type != input[i].type ||
                            batch[i].lifecycle != (removed ? sl::eValidUntilPresent : input[i].lifecycle) ||
                            batch[i].extent.width != input[i].extent.width || batch[i].extent.height != input[i].extent.height)
                            throw std::runtime_error("Incorrect mixed resource batch");
                    }
                }
                return sl::Result::eErrorIO;
            },
            [&](sl::Result status) { reports += status == sl::Result::eErrorIO; });
        if (result != sl::Result::eErrorIO || calls != 1 || reports != unsigned(filter))
            throw std::runtime_error("Duplicated submission or swallowed runtime error");
    };
    verify(tags, 5, true, true);
    if (tags[1].resource != &resource || tags[1].lifecycle != sl::eOnlyValidNow || tags[4].resource != &resource)
        return 1;
    verify(tags, 5, false, false);
    verify(tags, 1, true, false);
    verify(nullptr, 0, true, false);
    tags[1].resource = nullptr;
    verify(tags, 2, true, false);
    std::cout << "PASS: Streamline HUDLess removal, mixed inputs, original tags and error propagation\n";
}
