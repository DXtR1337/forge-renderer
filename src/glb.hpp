// SPDX-License-Identifier: MIT
#pragma once
#include "renderer.hpp"
namespace forge {
void writeGlb(std::ostream&, World&, const Options&, bool recordedTime);
}
