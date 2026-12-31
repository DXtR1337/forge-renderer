// SPDX-License-Identifier: MIT
#pragma once
#include "renderer.hpp"

namespace forge {
// Draw the world as an inked and painted film: flat tones, one cast shadow and strokes of varying width.
void renderInk(World&, const Options&, const Submit&);
void checkInkShaders(const std::filesystem::path&);
// Colours for a material nobody has styled. The averages of its colour and emission maps are linear.
InkStyle inkStyle(const Material&, V average, V emission);
// Read {"materials": [{"index": 0, "light": "#rrggbb", ...}]} and keep the changes for the materials it names.
void readInkStyles(const std::filesystem::path&, World&);
} // namespace forge
