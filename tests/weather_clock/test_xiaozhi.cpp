#include "xiaozhi_core.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <initializer_list>

using namespace weather_clock;

int main() {
    // 1. WebSocket URL parsing
    bool sec = false;
    char host[128]{}, path[128]{};
    int port = 0;
    assert(xiaozhi_parse_ws_url("wss://api.tenclass.net/xiaozhi/v1/", sec, host, sizeof(host), port, path, sizeof(path)));
    assert(sec && std::strcmp(host, "api.tenclass.net") == 0 && port == 443 && std::strcmp(path, "/xiaozhi/v1/") == 0);
    assert(xiaozhi_parse_ws_url("ws://192.168.1.5:8080/ws", sec, host, sizeof(host), port, path, sizeof(path)));
    assert(!sec && std::strcmp(host, "192.168.1.5") == 0 && port == 8080 && std::strcmp(path, "/ws") == 0);
    assert(!xiaozhi_parse_ws_url("https://bad.url/", sec, host, sizeof(host), port, path, sizeof(path)));

    // 2. Activation response: binding required must take priority over websocket field
    {
        const char *j = R"({"activation":{"code":"123456","message":"请输入绑定码"},"websocket":{"url":"wss://tmp/ws","token":"tok","version":2}})";
        XiaozhiActivationResult r{};
        assert(xiaozhi_parse_activation_response(j, std::strlen(j), r));
        assert(r.ok && r.binding_required && std::strcmp(r.binding_code, "123456") == 0);
        assert(r.ws_url[0] == '\0');
    }
    {
        const char *j = R"({"websocket":{"url":"wss://api.tenclass.net/xiaozhi/v1/","token":"abc123","version":3}})";
        XiaozhiActivationResult r{};
        assert(xiaozhi_parse_activation_response(j, std::strlen(j), r));
        assert(r.ok && !r.binding_required && r.ws_version == 3);
        assert(std::strcmp(r.ws_url, "wss://api.tenclass.net/xiaozhi/v1/") == 0);
        assert(std::strcmp(r.ws_token, "abc123") == 0);
    }

    // 3. Server hello
    {
        const char *j = R"({"type":"hello","transport":"websocket","session_id":"sess-99","audio_params":{"sample_rate":24000}})";
        char sid[32]{};
        int rate = 16000;
        assert(xiaozhi_parse_server_hello(j, std::strlen(j), sid, sizeof(sid), rate));
        assert(std::strcmp(sid, "sess-99") == 0 && rate == 24000);
    }

    // 4. Incoming events (STT, TTS, Emotion, filter "% ")
    {
        XiaozhiEvent ev{};
        const char *stt = R"({"type":"stt","text":"今天上海天气怎么样"})";
        assert(xiaozhi_parse_incoming_event(stt, std::strlen(stt), ev));
        assert(ev.type == XiaozhiEventType::Stt && std::strcmp(ev.text, "今天上海天气怎么样") == 0);

        const char *tts = R"({"type":"tts","state":"sentence_start","text":"上海今天多云\n26度"})";
        assert(xiaozhi_parse_incoming_event(tts, std::strlen(tts), ev));
        assert(ev.type == XiaozhiEventType::TtsSentenceStart && std::strcmp(ev.text, "上海今天多云 26度") == 0);

        const char *tool_marker = R"({"type":"tts","state":"sentence_start","text":"% get_weather..."})";
        assert(!xiaozhi_parse_incoming_event(tool_marker, std::strlen(tool_marker), ev));

        const char *emo = R"({"type":"llm","emotion":"happy"})";
        assert(xiaozhi_parse_incoming_event(emo, std::strlen(emo), ev));
        assert(ev.type == XiaozhiEventType::LlmEmotion && xiaozhi_face_emotion(XiaozhiState::Speaking, ev.emotion) == XiaozhiEmotion::Happy);
    }

    // 5. Binary audio framing (v1, v2, v3)
    {
        const uint8_t payload[5] = {0xAA, 0xBB, 0xCC, 0xDD, 0xEE};
        for (int ver : {1, 2, 3}) {
            uint8_t frame[64]{};
            size_t flen = 0, off = 0, plen = 0;
            assert(xiaozhi_pack_audio_frame(ver, payload, sizeof(payload), frame, sizeof(frame), flen));
            assert(xiaozhi_audio_payload_range(ver, frame, flen, off, plen));
            assert(plen == sizeof(payload) && std::memcmp(frame + off, payload, sizeof(payload)) == 0);
        }
    }

    // 6. MCP JSON-RPC handling
    {
        struct Mock { int vol = 70; char city[96]{}; } mock;
        XiaozhiMcpHost host{};
        host.user = &mock;
        host.get_status = [](void *u) {
            auto *m = static_cast<Mock *>(u);
            return XiaozhiDeviceStatus{true, 25.5f, 48.0f, 82, m->vol};
        };
        host.set_volume = [](void *u, int v) {
            static_cast<Mock *>(u)->vol = v;
            return true;
        };
        host.set_city = [](void *u, const char *c, char *rep, size_t cap) {
            std::snprintf(static_cast<Mock *>(u)->city, 96, "%s", c);
            std::snprintf(rep, cap, "{\"city\":\"%s\"}", c);
            return true;
        };

        char reply[4096]{}; // Match the service's MCP response capacity.
        bool has_reply = false;
        const char *list = R"({"type":"mcp","payload":{"id":1,"method":"tools/list"}})";
        assert(xiaozhi_handle_mcp_message(list, std::strlen(list), "s1", host, reply, sizeof(reply), has_reply));
        assert(has_reply && std::strstr(reply, "self.pomodoro") && std::strstr(reply, "self.music"));
        assert(std::strstr(reply, "self.weather.get_current"));
        assert(std::strstr(reply, "self.radio"));
        const char *city_call=R"({"type":"mcp","payload":{"id":31,"method":"tools/call","params":{"name":"self.weather.set_city","arguments":{"city":"呼和浩特市,内蒙古自治区"}}}})";
        assert(xiaozhi_handle_mcp_message(city_call,std::strlen(city_call),"s1",host,reply,sizeof(reply),has_reply));
        assert(has_reply && !std::strcmp(mock.city,"呼和浩特市,内蒙古自治区") && std::strstr(reply,"\"isError\":false"));
        host.radio = [](void *, const char *action, const char *query, char *out, size_t cap) {
            std::snprintf(out,cap,"radio:%s:%s",action,query); return true;
        };
        const char *radio = R"({"type":"mcp","payload":{"id":22,"method":"tools/call","params":{"name":"self.radio","arguments":{"action":"play","query":"中国之声"}}}})";
        assert(xiaozhi_handle_mcp_message(radio,std::strlen(radio),"s1",host,reply,sizeof(reply),has_reply));
        assert(has_reply && std::strstr(reply,"radio:play:中国之声"));
        const char *radio_sleep = R"({"type":"mcp","payload":{"id":24,"method":"tools/call","params":{"name":"self.radio","arguments":{"action":"sleep","minutes":30}}}})";
        assert(xiaozhi_handle_mcp_message(radio_sleep,std::strlen(radio_sleep),"s1",host,reply,sizeof(reply),has_reply));
        assert(has_reply && std::strstr(reply,"radio:sleep:30"));
        const char *radio_cancel = R"({"type":"mcp","payload":{"id":25,"method":"tools/call","params":{"name":"self.radio","arguments":{"action":"cancel_sleep"}}}})";
        assert(xiaozhi_handle_mcp_message(radio_cancel,std::strlen(radio_cancel),"s1",host,reply,sizeof(reply),has_reply));
        assert(has_reply && std::strstr(reply,"radio:cancel_sleep:"));
        for(const char *minutes : {"14","121","15.5","\"30\"","null"}) {
            char invalid[256];std::snprintf(invalid,sizeof(invalid),
                R"({"type":"mcp","payload":{"id":26,"method":"tools/call","params":{"name":"self.radio","arguments":{"action":"sleep","minutes":%s}}}})",minutes);
            assert(xiaozhi_handle_mcp_message(invalid,std::strlen(invalid),"s1",host,reply,sizeof(reply),has_reply));
            assert(has_reply && std::strstr(reply,"\"isError\":true"));
        }
        const char *radio_bad = R"({"type":"mcp","payload":{"id":23,"method":"tools/call","params":{"name":"self.radio","arguments":{"action":"erase"}}}})";
        assert(xiaozhi_handle_mcp_message(radio_bad,std::strlen(radio_bad),"s1",host,reply,sizeof(reply),has_reply));
        assert(has_reply && std::strstr(reply,"isError"));
        assert(std::strlen(reply) < sizeof(reply));
        const char *get_weather = R"({"type":"mcp","payload":{"id":15,"method":"tools/call","params":{"name":"self.weather.get_current","arguments":{}}}})";
        assert(xiaozhi_handle_mcp_message(get_weather, std::strlen(get_weather), "s1", host, reply, sizeof(reply), has_reply));
        assert(has_reply && std::strstr(reply, "\"isError\":true"));
        host.get_weather = [](void *, char *out, size_t cap) {
            std::snprintf(out, cap, "上海，多云，26.2℃；数据已过期");
            return true;
        };
        assert(xiaozhi_handle_mcp_message(get_weather, std::strlen(get_weather), "s1", host, reply, sizeof(reply), has_reply));
        assert(has_reply && std::strstr(reply, "上海") && std::strstr(reply, "数据已过期") && std::strstr(reply, "\"isError\":false"));
        host.get_weather = [](void *, char *out, size_t cap) {
            std::snprintf(out, cap, "暂无天气数据"); return false;
        };
        assert(xiaozhi_handle_mcp_message(get_weather, std::strlen(get_weather), "s1", host, reply, sizeof(reply), has_reply));
        assert(has_reply && std::strstr(reply, "暂无天气数据") && std::strstr(reply, "\"isError\":true"));
        const char *call_vol = R"({"type":"mcp","payload":{"jsonrpc":"2.0","id":7,"method":"tools/call","params":{"name":"self.audio_speaker.set_volume","arguments":{"volume":85}}}})";
        assert(xiaozhi_handle_mcp_message(call_vol, std::strlen(call_vol), "s1", host, reply, sizeof(reply), has_reply));
        assert(has_reply && mock.vol == 85 && std::strstr(reply, "\"id\":7") && std::strstr(reply, "\"isError\":false"));

        const char *call_st = R"({"type":"mcp","payload":{"jsonrpc":"2.0","id":"r2","method":"tools/call","params":{"name":"self.get_device_status","arguments":{}}}})";
        assert(xiaozhi_handle_mcp_message(call_st, std::strlen(call_st), "s1", host, reply, sizeof(reply), has_reply));
        assert(has_reply && std::strstr(reply, "\"id\":\"r2\"") && std::strstr(reply, "25.5"));

        int calls = 0;
        host.user = &calls;
        host.pomodoro = [](void *u, const char *action, uint32_t seconds, char *out, size_t cap) {
            ++*static_cast<int *>(u);
            assert(std::strcmp(action, "start") == 0 && seconds == 60);
            std::snprintf(out, cap, "timer applied");
            return true;
        };
        const char *pomo = R"({"type":"mcp","payload":{"id":9,"method":"tools/call","params":{"name":"self.pomodoro","arguments":{"action":"start","duration_seconds":60}}}})";
        assert(xiaozhi_handle_mcp_message(pomo, std::strlen(pomo), "s1", host, reply, sizeof(reply), has_reply));
        assert(calls == 1 && has_reply && std::strstr(reply, "\"isError\":false"));
        host.pomodoro = [](void *, const char *, uint32_t, char *, size_t) { return false; };
        assert(xiaozhi_handle_mcp_message(pomo, std::strlen(pomo), "s1", host, reply, sizeof(reply), has_reply));
        assert(has_reply && std::strstr(reply, "\"isError\":true"));
        host.pomodoro = [](void *, const char *, uint32_t, char *, size_t) -> bool { assert(false); return false; };
        const char *bad = R"({"type":"mcp","payload":{"id":10,"method":"tools/call","params":{"name":"self.pomodoro","arguments":{"action":"start","duration_seconds":0}}}})";
        assert(xiaozhi_handle_mcp_message(bad, std::strlen(bad), "s1", host, reply, sizeof(reply), has_reply));
        assert(has_reply && std::strstr(reply, "\"isError\":true"));

        struct MusicMock { int calls = 0; char last_action[24]{}; char last_query[64]{}; } mm;
        host.user = &mm;
        host.music = [](void *u, const char *action, const char *query, char *out, size_t cap) {
            auto *m = static_cast<MusicMock *>(u);
            ++m->calls;
            std::snprintf(m->last_action, sizeof(m->last_action), "%s", action ? action : "");
            std::snprintf(m->last_query, sizeof(m->last_query), "%s", query ? query : "");
            std::snprintf(out, cap, "准备播放《%s》", query && query[0] ? query : action);
            return true;
        };
        const char *m_play = R"({"type":"mcp","payload":{"id":11,"method":"tools/call","params":{"name":"self.music","arguments":{"action":"play","query":"夜曲"}}}})";
        assert(xiaozhi_handle_mcp_message(m_play, std::strlen(m_play), "s1", host, reply, sizeof(reply), has_reply));
        assert(has_reply && mm.calls == 1 && std::strcmp(mm.last_action, "play") == 0 &&
               std::strcmp(mm.last_query, "夜曲") == 0 && std::strstr(reply, "\"isError\":false"));

        const char *m_rand = R"({"type":"mcp","payload":{"id":12,"method":"tools/call","params":{"name":"self.music","arguments":{"action":"random"}}}})";
        assert(xiaozhi_handle_mcp_message(m_rand, std::strlen(m_rand), "s1", host, reply, sizeof(reply), has_reply));
        assert(has_reply && mm.calls == 2 && std::strcmp(mm.last_action, "random") == 0 && std::strstr(reply, "\"isError\":false"));

        const char *m_bad_play = R"({"type":"mcp","payload":{"id":13,"method":"tools/call","params":{"name":"self.music","arguments":{"action":"play"}}}})";
        assert(xiaozhi_handle_mcp_message(m_bad_play, std::strlen(m_bad_play), "s1", host, reply, sizeof(reply), has_reply));
        assert(has_reply && mm.calls == 2 && std::strstr(reply, "\"isError\":true"));

        const char *m_bad_act = R"({"type":"mcp","payload":{"id":14,"method":"tools/call","params":{"name":"self.music","arguments":{"action":"rewind"}}}})";
        assert(xiaozhi_handle_mcp_message(m_bad_act, std::strlen(m_bad_act), "s1", host, reply, sizeof(reply), has_reply));
        assert(has_reply && mm.calls == 2 && std::strstr(reply, "\"isError\":true"));
    }

    // 7. Progressive UTF-8 subtitle & 24k -> 16k resampling
    {
        char sub[64]{};
        xiaozhi_progressive_subtitle("你好世界", 80, 80, sub, sizeof(sub));
        assert(std::strcmp(sub, "你好") == 0);
        int16_t in24[1440]{};
        for (size_t i = 0; i < 1440; ++i) in24[i] = static_cast<int16_t>(i * 10);
        int16_t out16[960]{};
        size_t n = xiaozhi_resample_mono(in24, 1440, 24000, out16, 960, 16000);
        assert(n == 960 && out16[0] == 0 && out16[959] > 14000);
    }

    // 8. Voice exit phrase detection
    {
        assert(xiaozhi_city_matches("南京", "南京"));
        assert(xiaozhi_city_matches("南京市", "南京"));
        assert(!xiaozhi_city_matches("南", "南京"));
        assert(!xiaozhi_city_matches("南京路", "南京"));
        assert(!xiaozhi_city_matches("", "南京"));
        assert(xiaozhi_user_requested_exit("退出小智"));
        assert(xiaozhi_user_requested_exit("请帮我关闭小智吧"));
        assert(xiaozhi_user_requested_exit("退下吧。"));
        assert(xiaozhi_user_requested_exit("结束对话"));
        assert(!xiaozhi_user_requested_exit("关闭闹钟"));
        assert(!xiaozhi_user_requested_exit("今天天气怎么样"));
    }

    std::puts("xiaozhi_core host tests passed");
    return 0;
}
