#include "xiaozhi_session.h"
#include <cassert>
#include <cstring>
using namespace weather_clock;
int main() {
    XiaozhiReplyNavigation navigation;
    assert(!navigation.ready(100, true, true));
    navigation.request(100);
    assert(!navigation.ready(200, true, true)); // Previous reply cannot finish this request.
    navigation.reply_started();
    assert(!navigation.ready(300, false, true));
    assert(!navigation.ready(300, true, false));
    assert(!navigation.ready(16000, false, false)); // Never cut off an ongoing confirmation.
    assert(navigation.ready(300, true, true));
    navigation.cancel();
    assert(!navigation.ready(20000, true, true));
    navigation.request(100);
    assert(!navigation.ready(15099, false, true));
    assert(navigation.ready(15100, false, true)); // Server never answered.
    char data[32]{};
    XiaozhiWsAssembler ws(data, sizeof(data));
    assert(ws.append(1, false, 5, "he", 2) == 0);
    assert(ws.append(1, false, 5, "llo", 3) == 0);
    assert(ws.append(10, true, 1, "!", 1) == 0);
    assert(ws.append(0, true, 6, " world", 6) == 1);
    assert(ws.opcode() == 1 && ws.size() == 11);
    assert(std::strcmp(data, "hello world") == 0);
    assert(ws.append(1, false, 1, "x", 1) == 0);
    assert(ws.append(0, true, 0, "", 0) == 1);
    assert(ws.size() == 1 && data[0] == 'x');
    assert(ws.append(2, true, 3, "abc", 3) == 1);
    assert(ws.size() == 3 && ws.opcode() == 2);
    assert(ws.append(0, true, 1, "x", 1) == -1);
    XiaozhiWsAssembler oversized(data, sizeof(data));
    assert(oversized.append(1, true, 32, "x", 1) == -1);
    XiaozhiWsAssembler control(data, sizeof(data));
    assert(control.append(8, true, 0, "", 0) == 2);
    assert(xiaozhi_reply_state(false, false) == XiaozhiState::Listening);
    assert(xiaozhi_reply_state(false, true) == XiaozhiState::Speaking);
    assert(!xiaozhi_playback_settled(2000, 100, 1800, false));
    assert(!xiaozhi_playback_settled(2000, 1500, 1800, true));
    assert(!xiaozhi_playback_settled(2000, 100, 1950, true));
    assert(xiaozhi_playback_settled(2000, 100, 1800, true));
}
