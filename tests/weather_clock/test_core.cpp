#include "weather_core.h"
#include "shtc3_decode.h"
#include "calendar_lunar.h"
#include <cassert>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <initializer_list>
#include <fstream>
#include <string>

int main(int argc,char **argv) {
    using namespace weather_clock;
    assert(next_page(Page::Weather, -1) == Page::Schedule);
    assert(next_page(Page::Schedule, 1) == Page::Weather);
    assert(next_page(Page::Aggregate, 1) == Page::Schedule);
    History h{};
    h.record(1800000000, 25, 45);
    h.record(1800000005, 26, 44);
    assert(h.count == 1); // one bucket per five minutes
    assert(h.temperature_trend == 1 && h.humidity_trend == -1);
    h.record(1800000300, 26, 44);
    assert(h.count == 2);
    h.record(1700000000, 20, 60); // NTP rollback starts a new series
    assert(h.count == 1 && h.temperature_trend == 0);
    for (int i=1; i<400; ++i) h.record(1700000000+i*300, 20, 60);
    assert(h.count == History::Capacity);
    Weather w{};
    const char *json = R"({"current":{"temperature_2m":26.2,"relative_humidity_2m":58,"weather_code":2,"wind_speed_10m":9,"wind_direction_10m":120},"daily":{"time":["2026-06-02"],"weather_code":[2],"temperature_2m_max":[29],"temperature_2m_min":[22],"sunrise":["2026-06-02T05:05"],"sunset":["2026-06-02T19:00"]}})";
    assert(parse_weather(json, std::strlen(json), w));
    assert(w.valid && w.days == 1 && w.daily[0].high == 29);
    assert(!std::strcmp(w.daily[0].sunrise, "05:05"));
    Weather old = w;
    for (const char *bad : {"{}", "{", "null", "{\"current\":{\"temperature_2m\":null}}"}) {
        assert(!parse_weather(bad, std::strlen(bad), w));
        assert(!std::memcmp(&old, &w, sizeof(w)));
    }
    uint8_t raw[6] = {0xBE,0xEF,0x92,0x80,0x00,0xA2};
    float t=0, rh=0;
    assert(shtc3_crc(raw, 2) == 0x92);
    raw[5] = shtc3_crc(raw+3, 2);
    assert(shtc3_decode(raw, &t, &rh));
    assert(std::fabs(rh-50) < 0.01);
    raw[2] ^= 1;
    assert(!shtc3_decode(raw, &t, &rh));
    tm date{}; date.tm_year=126; date.tm_mon=1; date.tm_mday=17;
    CalendarDayInfo lunar{};
    assert(calendar_day_info(date, &lunar));
    assert(lunar.lunar_month == 1 && lunar.lunar_day == 1);
    char buf[48]; assert(calendar_format_lunar_date(lunar, buf, sizeof(buf)));
    assert(std::strstr(buf, "正月"));
    float lat=0,lon=0; char city[32]{};
    assert(parse_location("31.2304 121.4737 上海\n",lat,lon,city));
    assert(!std::strcmp(city,"上海"));
    assert(!parse_location("nan 121 上海",lat,lon,city));
    assert(!parse_location("91 121 上海",lat,lon,city));
    assert(!parse_location("31 121 \xe4\xb8",lat,lon,city));
    assert(!parse_location("31 121 123456789012345678901234567890123456",lat,lon,city));
    if(argc==2) {
        std::ifstream f(argv[1]);std::string data{std::istreambuf_iterator<char>(f),{}};
        assert(parse_weather(data.data(),data.size(),w));assert(w.days==7);
        std::printf("Live response parsed: %d days, %.1f C\n",w.days,double(w.temperature));
    }
    std::puts("weather-clock core tests passed");
}
