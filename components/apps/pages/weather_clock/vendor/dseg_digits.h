#pragma once
#include <stdint.h>
struct DsegGlyph { uint16_t bitmap_offset; uint8_t width,height,x_advance; int8_t x_offset,y_offset; };
struct DsegFont { const uint8_t *bitmap; const DsegGlyph *glyphs; const char *chars; uint8_t y_advance; };
