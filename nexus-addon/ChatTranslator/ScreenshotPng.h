#pragma once

#include "Translation.h"

namespace chat {
struct ScreenshotPng {
    uint32_t width, height;
    std::string base64;
};

std::optional<ScreenshotPng> EncodeScreenshot(const ScreenshotInput& input);
}
