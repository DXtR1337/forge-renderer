// SPDX-License-Identifier: MIT
#pragma once
#include "renderer.hpp"

namespace forge {
// Draw the world as an inked and painted film: flat tones, one cast shadow and strokes of varying width.
void renderInk(World&, const Options&, const Submit&);
void checkInkShaders(const std::filesystem::path&);
// Colours for a material nobody has styled, from its base colour and the key light.
InkStyle inkStyle(const Material&, V average, V tint);
// Read {"materials": [{"index": 0, "light": "#rrggbb", ...}]} and fill in the styles it names.
void readInkStyles(const std::filesystem::path&, World&);
} // namespace forge
