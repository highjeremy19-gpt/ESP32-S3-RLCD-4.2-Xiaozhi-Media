#include "alarm_memo_store.h"
#include "weather_clock/xiaozhi_core.h"

#include <cassert>
#include <cstdio>
#include <cstring>

using namespace weather_clock;

static bool host_alarm(void *, const char *action, int id, int hour, int minute,
                       const char *repeat, const char *label, char *reply, size_t cap) {
    return alarm_control_mcp(action, id, hour, minute, repeat, label, reply, cap);
}

static bool host_memo(void *, const char *action, int id, const char *text,
                      bool pinned, char *reply, size_t cap) {
    return memo_control_mcp(action, id, text, pinned, reply, cap);
}

int main() {
    alarm_memo_store_reset_for_test();

    /* 1. Alarm CRUD + sorting + trigger + ONCE auto-disable */
    uint16_t id1 = 0, id2 = 0;
    assert(alarm_store_add(8, 0, ALARM_REPEAT_WEEKDAYS, "吃药", 1, &id1) >= 0);
    assert(alarm_store_add(7, 30, ALARM_REPEAT_ONCE, "起床", 0, &id2) >= 0);
    assert(alarm_store_count() == 2);

    alarm_item_t a0{};
    assert(alarm_store_get(0, &a0));
    assert(a0.hour == 7 && a0.minute == 30 && a0.id == id2); /* sorted earlier */

    /* Weekday check: Sunday (wday=0) should NOT trigger weekdays alarm */
    alarm_item_t fired{};
    assert(!alarm_store_check_trigger(2026, 11, 29, 0, 8, 0, &fired));
    /* Monday (wday=1) SHOULD trigger weekdays alarm once per minute */
    assert(alarm_store_check_trigger(2026, 11, 30, 1, 8, 0, &fired));
    assert(fired.id == id1);
    assert(!alarm_store_check_trigger(2026, 11, 30, 1, 8, 0, &fired)); /* no double-fire */

    /* ONCE alarm disables itself after firing */
    assert(alarm_store_check_trigger(2026, 11, 30, 1, 7, 30, &fired));
    assert(fired.id == id2);
    assert(alarm_store_get(0, &a0) && a0.enabled == 0);

    /* 2. Memo CRUD + pin/done sorting + clear_done */
    uint16_t m1 = 0, m2 = 0, m3 = 0;
    assert(memo_store_add("普通待办", "11-28", false, &m1) >= 0);
    assert(memo_store_add("置顶事项", "11-28", true, &m2) >= 0);
    assert(memo_store_add("已完成项", "11-27", false, &m3) >= 0);
    int idx3 = memo_store_find_by_id(m3);
    assert(idx3 >= 0 && memo_store_toggle_done(idx3, nullptr));

    memo_item_t top{}, bottom{};
    assert(memo_store_get(0, &top) && top.id == m2 && top.pinned == 1);
    assert(memo_store_get(2, &bottom) && bottom.id == m3 && bottom.done == 1);
    assert(memo_store_pending_count() == 2);
    assert(memo_store_clear_done() == 1);
    assert(memo_store_count() == 2);

    /* 3. Xiaozhi MCP tools/list & tools/call for self.alarm and self.memo */
    XiaozhiMcpHost host{};
    host.alarm = host_alarm;
    host.memo = host_memo;
    char reply[4096]{};
    bool has_reply = false;

    const char *list_req = "{\"type\":\"mcp\",\"payload\":{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"tools/list\"}}";
    assert(xiaozhi_handle_mcp_message(list_req, std::strlen(list_req), "sid", host, reply, sizeof(reply), has_reply));
    assert(has_reply);
    assert(std::strstr(reply, "self.alarm") != nullptr);
    assert(std::strstr(reply, "self.memo") != nullptr);

    const char *add_alarm =
        "{\"type\":\"mcp\",\"payload\":{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"tools/call\","
        "\"params\":{\"name\":\"self.alarm\",\"arguments\":{\"action\":\"add\",\"hour\":9,\"minute\":15,\"repeat\":\"daily\",\"label\":\"晨会\"}}}}";
    assert(xiaozhi_handle_mcp_message(add_alarm, std::strlen(add_alarm), "sid", host, reply, sizeof(reply), has_reply));
    assert(has_reply && std::strstr(reply, "\"isError\":false") != nullptr && std::strstr(reply, "09:15") != nullptr);

    const char *add_memo =
        "{\"type\":\"mcp\",\"payload\":{\"jsonrpc\":\"2.0\",\"id\":3,\"method\":\"tools/call\","
        "\"params\":{\"name\":\"self.memo\",\"arguments\":{\"action\":\"add\",\"text\":\"带充电器\",\"pinned\":true}}}}";
    assert(xiaozhi_handle_mcp_message(add_memo, std::strlen(add_memo), "sid", host, reply, sizeof(reply), has_reply));
    assert(has_reply && std::strstr(reply, "\"isError\":false") != nullptr && std::strstr(reply, "带充电器") != nullptr);

    std::printf("test_alarm_memo PASSED (alarms=%d memos=%d)\n", alarm_store_count(), memo_store_count());
    return 0;
}
