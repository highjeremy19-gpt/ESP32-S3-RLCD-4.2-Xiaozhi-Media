// Only symbols unavailable through the shared system font's UTF-8 lookup.
#include "vendor/home_fonts.h"
#include "vendor/home_font_data.h"
#include <algorithm>
#include <cstddef>

namespace home_fonts {
template <size_t N,size_t D>
const uint8_t *lookup(const uint16_t (&points)[N],const uint8_t (&pixels)[D],
                      uint32_t codepoint,int size) {
    const auto *found=std::lower_bound(points,points+N,codepoint);
    if(found==points+N || *found!=codepoint)return nullptr;
    return pixels+size_t(found-points)*((size*size+7)/8);
}

const uint8_t *glyph(uint32_t codepoint,int size,bool /*bold*/) {
    if(size==16)return lookup(symbol16_codepoints,symbols16,codepoint,size);
    if(size==20)return lookup(symbol20_codepoints,symbols20,codepoint,size);
    if(size==24)return lookup(symbol24_codepoints,symbols24,codepoint,size);
    return nullptr;
}
} // namespace home_fonts
