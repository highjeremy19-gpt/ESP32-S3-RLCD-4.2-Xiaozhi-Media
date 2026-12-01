#include "weather_mcp.h"
#include <cassert>
#include <cstring>
using namespace weather_clock;
int main() {
    Weather weather{};
    char reply[320];
    assert(!format_weather_snapshot("上海", weather, 0, 1800000000, true, reply, sizeof(reply)));
    assert(std::strstr(reply, "暂无天气数据"));
    weather.valid=true;weather.temperature=26.2f;weather.humidity=58;weather.wind=9;weather.code=2;
    assert(format_weather_snapshot("上海",weather,1800000000,1800000100,true,reply,sizeof(reply)));
    assert(std::strstr(reply,"上海")&&std::strstr(reply,"26.2")&&std::strstr(reply,"有效"));
    assert(format_weather_snapshot("上海",weather,1800000000,1800001000,true,reply,sizeof(reply)));
    assert(std::strstr(reply,"已过期"));
    assert(format_weather_snapshot("上海",weather,1800000000,1799999999,true,reply,sizeof(reply)));
    assert(std::strstr(reply,"无法判断"));
    assert(format_weather_snapshot("上海",weather,1800000000,1800000100,false,reply,sizeof(reply)));
    assert(std::strstr(reply,"无法判断"));
    char small[8];
    assert(!format_weather_snapshot("上海",weather,1800000000,1800000100,true,small,sizeof(small)));
}
