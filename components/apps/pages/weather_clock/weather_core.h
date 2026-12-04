#pragma once
#include "xiaozhi_core.h"
#include <cstddef>
#include <cstdint>
#include <ctime>

namespace weather_clock {
enum class Page { Weather, Gallery, Dashboard, Indoor, Calendar, History, Aggregate, Count };
Page next_page(Page page, int delta);
const char *page_name(Page page);
struct Day {
    char date[11]{};
    int code{};
    float high{}, low{};
    char sunrise[6]{}, sunset[6]{};
};
struct Weather {
    bool valid{};
    float temperature{}, humidity{}, wind{}, direction{};
    int code{}, days{};
    Day daily[7]{};
};
// Commit only a complete, validated response. Failure leaves out unchanged.
bool parse_weather(const char *json, size_t length, Weather &out);
const char *condition(int code);
bool parse_location(const char *line,float &latitude,float &longitude,char (&city)[32]);
struct Sample { int64_t at{}; float temperature{}, humidity{}; };
struct History {
    static constexpr int Capacity = 288; // 24 hours, 5-minute buckets
    Sample samples[Capacity]{};
    int count{}, head{}, temperature_trend{}, humidity_trend{};
    Sample previous{};
    void record(int64_t at, float temperature, float humidity);
    const Sample &chronological(int i) const;
};
struct Model {
    Page page = Page::Weather;
    tm local{};
    bool time_valid{}, online{}, wifi_enabled = true, sensor_valid{}, loading{}, hide_seconds{};
    int battery = -1;
    char city[32] = "未设置城市";
    char status[64] = "按确认键设置城市";
    Weather weather{};
    History history{};
    float temperature{}, humidity{};
    int64_t weather_at{}, now{};
    int month_offset{};
};
}
