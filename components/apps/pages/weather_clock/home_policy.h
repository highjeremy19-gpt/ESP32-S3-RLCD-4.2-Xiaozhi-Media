#pragma once
#include <cstdint>

namespace weather_clock {
inline const char *home_greeting(int hour,bool time_valid) {
    if(!time_valid)return "你好";
    if(hour<5 || hour>=23)return "夜深了";
    if(hour<9)return "早安";
    if(hour<11)return "上午好";
    if(hour<14)return "午安";
    if(hour<18)return "下午好";
    return "晚上好";
}
inline int home_wrap(int index, int count) {
    return count > 0 ? (index % count + count) % count : -1;
}
// Keep an unwrapped position so crossing the first/last app never reverses the wheel.
struct HomeDial {
    int target{};
    float from{}, position{};
    uint32_t started{}, painted{};
    bool moving{};
    bool sample(uint32_t now) {
        if (!moving) return false;
        float t = float(uint32_t(now - started)) / 240.f;
        if (t >= 1.f) { position = float(target); moving = false; }
        else { float inv = 1.f - t; position = from + (float(target) - from) * (1.f - inv*inv*inv); }
        return true;
    }
    void step(int delta, uint32_t now) {
        sample(now); from = position; target += delta; started = now; moving = true;
    }
    void snap(int index) { target = index; from = position = float(index); moving = false; }
};
}
