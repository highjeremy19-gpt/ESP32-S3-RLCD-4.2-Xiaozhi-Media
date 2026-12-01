// Desktop fallback symbols. Font data and notices use SIL OFL 1.1.
#pragma once
#include <cstdint>

namespace home_fonts {
// Immutable symbol pixels; returned pointers remain valid without a decode cache.
const uint8_t *glyph(uint32_t codepoint,int size,bool bold);
} // namespace home_fonts
