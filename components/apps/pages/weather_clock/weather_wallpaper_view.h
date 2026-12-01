#pragma once
#include "weather_view.h"
namespace weather_clock {
// Dedicated static wallpaper; never calls the application's page renderer.
void render_weather_wallpaper(const Canvas &canvas, const Model &model, unsigned power, unsigned connections);
}
