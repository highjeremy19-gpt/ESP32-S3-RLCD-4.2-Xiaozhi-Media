#pragma once
#include "weather_core.h"
namespace weather_clock {
// Identical rasterizer on device and host; glyph source is supplied by LinTOS.
struct Canvas {
    void *user;
    void (*pixel)(void *,int,int,bool); // true = black
    const uint8_t *(*glyph)(void *,const char *,int &width); // MSB first, 16 rows
};
struct XiaozhiScreen {
    tm local{};
    bool time_valid{}, online{};
    int battery = -1;
    XiaozhiView xiaozhi{};
};
void render_weather_icon(const Canvas &canvas,int x,int y,int size,int code);
void render(const Canvas &canvas,const Model &model);
void render_xiaozhi(const Canvas &canvas,const XiaozhiScreen &screen);
void render_xiaozhi_face(const Canvas &canvas,const XiaozhiView &view,int x,int y,int width,int height);
}
