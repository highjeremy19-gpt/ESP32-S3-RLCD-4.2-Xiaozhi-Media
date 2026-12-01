#include "xiaozhi_core.h"
#define JSMN_STATIC
#include "vendor/jsmn.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <new>

#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#endif

namespace weather_clock {
namespace {

constexpr int kJsonMaxTokens = 512;

size_t utf8_char_len(const char *s) {
    if (!s || !*s) return 0;
    unsigned char c = static_cast<unsigned char>(*s);
    if (c < 0x80) return 1;
    if ((c & 0xE0) == 0xC0) return (s[1] && (s[1] & 0xC0) == 0x80) ? 2 : 1;
    if ((c & 0xF0) == 0xE0) return (s[1] && s[2] && (s[1] & 0xC0) == 0x80 && (s[2] & 0xC0) == 0x80) ? 3 : 1;
    if ((c & 0xF8) == 0xF0) return (s[1] && s[2] && s[3] && (s[1] & 0xC0) == 0x80 && (s[2] & 0xC0) == 0x80 && (s[3] & 0xC0) == 0x80) ? 4 : 1;
    return 1;
}

int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

void append_utf8(uint32_t cp, char *out, size_t cap, size_t &pos) {
    if (cp < 0x80) {
        if (pos + 1 < cap) out[pos++] = static_cast<char>(cp);
    } else if (cp < 0x800) {
        if (pos + 2 < cap) {
            out[pos++] = static_cast<char>(0xC0 | (cp >> 6));
            out[pos++] = static_cast<char>(0x80 | (cp & 0x3F));
        }
    } else if (cp < 0x10000) {
        if (pos + 3 < cap) {
            out[pos++] = static_cast<char>(0xE0 | (cp >> 12));
            out[pos++] = static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out[pos++] = static_cast<char>(0x80 | (cp & 0x3F));
        }
    } else if (cp <= 0x10FFFF) {
        if (pos + 4 < cap) {
            out[pos++] = static_cast<char>(0xF0 | (cp >> 18));
            out[pos++] = static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
            out[pos++] = static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out[pos++] = static_cast<char>(0x80 | (cp & 0x3F));
        }
    }
}

void json_unescape(const char *src, size_t len, char *out, size_t cap) {
    if (!out || cap == 0) return;
    size_t pos = 0;
    for (size_t i = 0; i < len && pos + 1 < cap; ++i) {
        if (src[i] == '\\' && i + 1 < len) {
            char next = src[++i];
            switch (next) {
                case '"': out[pos++] = '"'; break;
                case '\\': out[pos++] = '\\'; break;
                case '/': out[pos++] = '/'; break;
                case 'b': out[pos++] = '\b'; break;
                case 'f': out[pos++] = '\f'; break;
                case 'n': out[pos++] = ' '; break;
                case 'r': break;
                case 't': out[pos++] = ' '; break;
                case 'u':
                    if (i + 4 < len) {
                        int h0 = hex_val(src[i + 1]), h1 = hex_val(src[i + 2]);
                        int h2 = hex_val(src[i + 3]), h3 = hex_val(src[i + 4]);
                        if (h0 >= 0 && h1 >= 0 && h2 >= 0 && h3 >= 0) {
                            uint32_t cp = static_cast<uint32_t>((h0 << 12) | (h1 << 8) | (h2 << 4) | h3);
                            i += 4;
                            if (cp >= 0xD800 && cp <= 0xDBFF && i + 6 < len &&
                                src[i + 1] == '\\' && src[i + 2] == 'u') {
                                int l0 = hex_val(src[i + 3]), l1 = hex_val(src[i + 4]);
                                int l2 = hex_val(src[i + 5]), l3 = hex_val(src[i + 6]);
                                if (l0 >= 0 && l1 >= 0 && l2 >= 0 && l3 >= 0) {
                                    uint32_t low = static_cast<uint32_t>((l0 << 12) | (l1 << 8) | (l2 << 4) | l3);
                                    if (low >= 0xDC00 && low <= 0xDFFF) {
                                        cp = 0x10000 + (((cp - 0xD800) << 10) | (low - 0xDC00));
                                        i += 6;
                                    }
                                }
                            }
                            append_utf8(cp, out, cap, pos);
                        }
                    }
                    break;
                default:
                    out[pos++] = next;
                    break;
            }
        } else {
            out[pos++] = src[i];
        }
    }
    out[pos] = '\0';
}

void json_escape(const char *src, char *out, size_t cap) {
    if (!out || cap == 0) return;
    size_t pos = 0;
    for (const char *p = src ? src : ""; *p && pos + 1 < cap; ++p) {
        unsigned char c = static_cast<unsigned char>(*p);
        if (c == '"' || c == '\\') {
            if (pos + 2 >= cap) break;
            out[pos++] = '\\';
            out[pos++] = static_cast<char>(c);
        } else if (c == '\n') {
            if (pos + 2 >= cap) break;
            out[pos++] = '\\';
            out[pos++] = 'n';
        } else if (c == '\r') {
            continue;
        } else if (c < 0x20) {
            continue;
        } else {
            out[pos++] = static_cast<char>(c);
        }
    }
    out[pos] = '\0';
}

struct JsonDoc {
    const char *s = nullptr;
    jsmntok_t tokens[kJsonMaxTokens]{};
    int count = 0;

    JsonDoc(const char *data, size_t len) : s(data) {
        if (!data || len == 0) return;
        jsmn_parser p;
        jsmn_init(&p);
        count = jsmn_parse(&p, data, len, tokens, kJsonMaxTokens);
        if (count <= 0 || tokens[0].type != JSMN_OBJECT) count = 0;
    }

    int skip(int i) const {
        if (i < 0 || i >= count) return count;
        int end = tokens[i].end;
        for (++i; i < count && tokens[i].start < end; ++i) {}
        return i;
    }

    int field(int obj, const char *name) const {
        if (obj < 0 || obj >= count || tokens[obj].type != JSMN_OBJECT) return -1;
        size_t nlen = std::strlen(name);
        for (int i = obj + 1; i < count && tokens[i].start < tokens[obj].end;) {
            if (tokens[i].type != JSMN_STRING || i + 1 >= count) return -1;
            int klen = tokens[i].end - tokens[i].start;
            if (klen == static_cast<int>(nlen) && std::memcmp(s + tokens[i].start, name, nlen) == 0) {
                return i + 1;
            }
            i = skip(i + 1);
        }
        return -1;
    }

    bool str(int i, char *out, size_t cap) const {
        if (i < 0 || i >= count || tokens[i].type != JSMN_STRING || !out || cap == 0) return false;
        json_unescape(s + tokens[i].start, static_cast<size_t>(tokens[i].end - tokens[i].start), out, cap);
        return true;
    }

    bool integer(int i, int &out) const {
        if (i < 0 || i >= count || tokens[i].type != JSMN_PRIMITIVE) return false;
        int n = tokens[i].end - tokens[i].start;
        if (n <= 0 || n >= 24) return false;
        char buf[24];
        std::memcpy(buf, s + tokens[i].start, static_cast<size_t>(n));
        buf[n] = '\0';
        char *end = nullptr;
        long v = std::strtol(buf, &end, 10);
        if (end != buf + n) return false;
        out = static_cast<int>(v);
        return true;
    }

    bool raw_token(int i, char *out, size_t cap) const {
        if (i < 0 || i >= count || !out || cap == 0) return false;
        size_t n = static_cast<size_t>(tokens[i].end - tokens[i].start);
        if (tokens[i].type == JSMN_STRING) {
            if (n + 3 > cap) return false;
            out[0] = '"';
            std::memcpy(out + 1, s + tokens[i].start, n);
            out[n + 1] = '"';
            out[n + 2] = '\0';
            return true;
        }
        if (n + 1 > cap) return false;
        std::memcpy(out, s + tokens[i].start, n);
        out[n] = '\0';
        return true;
    }
};

std::unique_ptr<JsonDoc, void (*)(JsonDoc *)> alloc_json_doc(const char *json, size_t len) {
#ifdef ESP_PLATFORM
    void *mem = heap_caps_malloc(sizeof(JsonDoc), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!mem) mem = std::malloc(sizeof(JsonDoc));
#else
    void *mem = std::malloc(sizeof(JsonDoc));
#endif
    if (!mem) return {nullptr, [](JsonDoc *) {}};
    return {new (mem) JsonDoc(json, len), [](JsonDoc *p) {
                if (p) {
                    p->~JsonDoc();
                    std::free(p);
                }
            }};
}

bool eq(const char *a, const char *b) {
    return a && b && std::strcmp(a, b) == 0;
}

} // namespace

XiaozhiEmotion xiaozhi_face_emotion(XiaozhiState state, const char *emotion) {
    if (eq(emotion, "sad") || eq(emotion, "crying")) return XiaozhiEmotion::Sad;
    if (eq(emotion, "angry")) return XiaozhiEmotion::Angry;
    if (eq(emotion, "surprised") || eq(emotion, "shocked")) return XiaozhiEmotion::Surprised;
    if (eq(emotion, "thinking") || eq(emotion, "confused") || eq(emotion, "embarrassed")) return XiaozhiEmotion::Thinking;
    if (eq(emotion, "sleepy")) return XiaozhiEmotion::Sleepy;
    if (eq(emotion, "cool")) return XiaozhiEmotion::Cool;
    if (eq(emotion, "happy") || eq(emotion, "laughing") || eq(emotion, "funny") ||
        eq(emotion, "loving") || eq(emotion, "winking") || eq(emotion, "relaxed") ||
        eq(emotion, "delicious") || eq(emotion, "kissy") || eq(emotion, "confident") ||
        eq(emotion, "silly")) {
        return XiaozhiEmotion::Happy;
    }
    if (state == XiaozhiState::Error || state == XiaozhiState::NoMic) return XiaozhiEmotion::Sad;
    return XiaozhiEmotion::Neutral;
}

bool xiaozhi_parse_ws_url(const char *url,
                          bool &secure,
                          char *host, size_t host_cap,
                          int &port,
                          char *path, size_t path_cap) {
    if (!url || !host || host_cap < 2 || !path || path_cap < 2) return false;
    const char *cursor = nullptr;
    if (std::strncmp(url, "wss://", 6) == 0) {
        secure = true;
        cursor = url + 6;
        port = 443;
    } else if (std::strncmp(url, "ws://", 5) == 0) {
        secure = false;
        cursor = url + 5;
        port = 80;
    } else {
        return false;
    }
    const char *path_start = std::strchr(cursor, '/');
    const char *host_end = path_start ? path_start : cursor + std::strlen(cursor);
    const char *colon = nullptr;
    for (const char *it = cursor; it < host_end; ++it) {
        if (*it == ':') colon = it;
    }
    size_t hlen = static_cast<size_t>((colon ? colon : host_end) - cursor);
    if (hlen == 0 || hlen >= host_cap) return false;
    std::memcpy(host, cursor, hlen);
    host[hlen] = '\0';
    if (colon) {
        char *end = nullptr;
        long p = std::strtol(colon + 1, &end, 10);
        if (end != host_end || p <= 0 || p > 65535) return false;
        port = static_cast<int>(p);
    }
    const char *src_path = path_start ? path_start : "/";
    size_t plen = std::strlen(src_path);
    if (plen >= path_cap) return false;
    std::memcpy(path, src_path, plen + 1);
    return true;
}

bool xiaozhi_parse_activation_response(const char *json, size_t len, XiaozhiActivationResult &out) {
    out = {};
    auto doc = alloc_json_doc(json, len);
    if (!doc || doc->count == 0) return false;

    int act = doc->field(0, "activation");
    if (act >= 0 && doc->tokens[act].type == JSMN_OBJECT) {
        doc->str(doc->field(act, "code"), out.binding_code, sizeof(out.binding_code));
        doc->str(doc->field(act, "message"), out.message, sizeof(out.message));
        doc->str(doc->field(act, "challenge"), out.challenge, sizeof(out.challenge));
    }
    if (out.binding_code[0] != '\0') {
        out.binding_required = true;
        out.ok = true;
        return true;
    }
    int ws = doc->field(0, "websocket");
    if (ws >= 0 && doc->tokens[ws].type == JSMN_OBJECT) {
        doc->str(doc->field(ws, "url"), out.ws_url, sizeof(out.ws_url));
        doc->str(doc->field(ws, "token"), out.ws_token, sizeof(out.ws_token));
        int ver = 1;
        if (doc->integer(doc->field(ws, "version"), ver) && ver >= 1 && ver <= 3) {
            out.ws_version = ver;
        }
    }
    out.ok = out.ws_url[0] != '\0';
    return out.ok;
}

bool xiaozhi_parse_server_hello(const char *json, size_t len,
                                char *session_id, size_t session_id_cap,
                                int &output_sample_rate) {
    if (!session_id || session_id_cap < 2) return false;
    session_id[0] = '\0';
    auto doc = alloc_json_doc(json, len);
    if (!doc || doc->count == 0) return false;

    char type[32]{}, transport[32]{};
    if (!doc->str(doc->field(0, "type"), type, sizeof(type)) || !eq(type, "hello")) return false;
    if (!doc->str(doc->field(0, "transport"), transport, sizeof(transport)) || !eq(transport, "websocket")) return false;
    if (!doc->str(doc->field(0, "session_id"), session_id, session_id_cap) || session_id[0] == '\0') return false;

    int audio = doc->field(0, "audio_params");
    if (audio >= 0 && doc->tokens[audio].type == JSMN_OBJECT) {
        int rate = 0;
        if (doc->integer(doc->field(audio, "sample_rate"), rate) && (rate == 16000 || rate == 24000)) {
            output_sample_rate = rate;
        }
    }
    return true;
}

bool xiaozhi_parse_incoming_event(const char *json, size_t len, XiaozhiEvent &out) {
    out = {};
    auto doc = alloc_json_doc(json, len);
    if (!doc || doc->count == 0) return false;

    char type[32]{}, state[32]{};
    if (!doc->str(doc->field(0, "type"), type, sizeof(type))) return false;
    if (eq(type, "mcp")) {
        out.type = XiaozhiEventType::Mcp;
        return true;
    }
    if (eq(type, "tts")) {
        if (!doc->str(doc->field(0, "state"), state, sizeof(state))) return false;
        if (eq(state, "start")) {
            out.type = XiaozhiEventType::TtsStart;
            return true;
        }
        if (eq(state, "stop")) {
            out.type = XiaozhiEventType::TtsStop;
            return true;
        }
        if (eq(state, "sentence_start") && doc->str(doc->field(0, "text"), out.text, sizeof(out.text))) {
            if (std::strncmp(out.text, "% ", 2) == 0) {
                out.type = XiaozhiEventType::Unknown;
                out.text[0] = '\0';
                return false;
            }
            out.type = XiaozhiEventType::TtsSentenceStart;
            return true;
        }
    } else if (eq(type, "stt")) {
        if (doc->str(doc->field(0, "text"), out.text, sizeof(out.text))) {
            out.type = XiaozhiEventType::Stt;
            return true;
        }
    } else if (eq(type, "llm")) {
        if (doc->str(doc->field(0, "emotion"), out.emotion, sizeof(out.emotion))) {
            out.type = XiaozhiEventType::LlmEmotion;
            return true;
        }
    }
    return false;
}

void xiaozhi_format_ws_headers(char *out, size_t cap, int version,
                               const char *device_id, const char *client_id) {
    if (!out || cap == 0) return;
    std::snprintf(out, cap, "Protocol-Version: %d\r\nDevice-Id: %s\r\nClient-Id: %s\r\n",
                  version > 0 ? version : 1,
                  device_id ? device_id : "",
                  client_id ? client_id : "");
}

void xiaozhi_format_ws_auth(char *out, size_t cap, const char *token) {
    if (!out || cap == 0) return;
    if (!token || !token[0]) {
        out[0] = '\0';
        return;
    }
    std::snprintf(out, cap, "%s%s", std::strchr(token, ' ') ? "" : "Bearer ", token);
}

void xiaozhi_format_client_hello(char *out, size_t cap, int version) {
    if (!out || cap == 0) return;
    std::snprintf(out, cap,
                  "{\"type\":\"hello\",\"version\":%d,\"features\":{\"mcp\":true},"
                  "\"transport\":\"websocket\",\"audio_params\":{\"format\":\"opus\","
                  "\"sample_rate\":16000,\"channels\":1,\"frame_duration\":60}}",
                  version > 0 ? version : 1);
}

void xiaozhi_format_listen_start(char *out, size_t cap, const char *session_id) {
    if (!out || cap == 0 || !session_id) return;
    std::snprintf(out, cap,
                  "{\"session_id\":\"%s\",\"type\":\"listen\",\"state\":\"start\",\"mode\":\"auto\"}",
                  session_id);
}

void xiaozhi_format_listen_stop(char *out, size_t cap, const char *session_id) {
    if (!out || cap == 0 || !session_id) return;
    std::snprintf(out, cap,
                  "{\"session_id\":\"%s\",\"type\":\"listen\",\"state\":\"stop\"}",
                  session_id);
}

void xiaozhi_format_abort(char *out, size_t cap, const char *session_id, const char *reason) {
    if (!out || cap == 0 || !session_id) return;
    std::snprintf(out, cap,
                  "{\"session_id\":\"%s\",\"type\":\"abort\",\"reason\":\"%s\"}",
                  session_id,
                  reason ? reason : "user_interrupted");
}

size_t xiaozhi_audio_header_size(int version) {
    if (version == 2) return 16;
    if (version == 3) return 4;
    return 0;
}

bool xiaozhi_audio_payload_range(int version, const uint8_t *frame, size_t frame_len,
                                 size_t &offset, size_t &payload_len) {
    offset = 0;
    payload_len = 0;
    if (!frame || frame_len == 0) return false;
    size_t hdr = xiaozhi_audio_header_size(version);
    if (hdr == 0) {
        payload_len = frame_len;
        return true;
    }
    if (frame_len <= hdr) return false;
    size_t declared = 0;
    if (version == 2) {
        declared = (static_cast<size_t>(frame[12]) << 24) |
                   (static_cast<size_t>(frame[13]) << 16) |
                   (static_cast<size_t>(frame[14]) << 8) |
                   static_cast<size_t>(frame[15]);
    } else if (version == 3) {
        declared = (static_cast<size_t>(frame[2]) << 8) |
                   static_cast<size_t>(frame[3]);
    }
    if (declared == 0 || declared > frame_len - hdr) return false;
    offset = hdr;
    payload_len = declared;
    return true;
}

bool xiaozhi_pack_audio_frame(int version, const uint8_t *opus, size_t opus_len,
                              uint8_t *out, size_t out_cap, size_t &out_len) {
    out_len = 0;
    if (!opus || opus_len == 0 || !out) return false;
    size_t hdr = xiaozhi_audio_header_size(version);
    if (hdr + opus_len > out_cap) return false;
    if (version == 2) {
        out[0] = 0;
        out[1] = 2;
        std::memset(out + 2, 0, 10);
        out[12] = static_cast<uint8_t>((opus_len >> 24) & 0xFF);
        out[13] = static_cast<uint8_t>((opus_len >> 16) & 0xFF);
        out[14] = static_cast<uint8_t>((opus_len >> 8) & 0xFF);
        out[15] = static_cast<uint8_t>(opus_len & 0xFF);
    } else if (version == 3) {
        if (opus_len > 0xFFFF) return false;
        out[0] = 0;
        out[1] = 0;
        out[2] = static_cast<uint8_t>((opus_len >> 8) & 0xFF);
        out[3] = static_cast<uint8_t>(opus_len & 0xFF);
    }
    std::memcpy(out + hdr, opus, opus_len);
    out_len = hdr + opus_len;
    return true;
}

bool xiaozhi_handle_mcp_message(const char *json, size_t len,
                                const char *session_id,
                                const XiaozhiMcpHost &host,
                                char *reply, size_t reply_cap,
                                bool &has_reply) {
    has_reply = false;
    if (reply && reply_cap > 0) reply[0] = '\0';
    auto doc = alloc_json_doc(json, len);
    if (!doc || doc->count == 0) return false;

    char type[16]{};
    if (!doc->str(doc->field(0, "type"), type, sizeof(type)) || !eq(type, "mcp")) return false;

    int payload = doc->field(0, "payload");
    if (payload < 0 || doc->tokens[payload].type != JSMN_OBJECT) return true;

    char method[48]{};
    if (!doc->str(doc->field(payload, "method"), method, sizeof(method))) return true;
    if (std::strncmp(method, "notifications", 13) == 0) return true;

    char id_raw[48]{};
    if (!doc->raw_token(doc->field(payload, "id"), id_raw, sizeof(id_raw))) return true;
    if (!reply || reply_cap < 128 || !session_id) return true;

    if (eq(method, "initialize")) {
        int n = std::snprintf(
            reply, reply_cap,
            "{\"session_id\":\"%s\",\"type\":\"mcp\",\"payload\":"
            "{\"jsonrpc\":\"2.0\",\"id\":%s,\"result\":"
            "{\"protocolVersion\":\"2024-11-05\",\"capabilities\":{\"tools\":{}},"
            "\"serverInfo\":{\"name\":\"LinTOS-WeatherClock\",\"version\":\"1.0\"}}}}",
            session_id, id_raw);
        has_reply = n > 0 && static_cast<size_t>(n) < reply_cap;
        return true;
    }

    if (eq(method, "tools/list")) {
        int n = std::snprintf(
            reply, reply_cap,
            "{\"session_id\":\"%s\",\"type\":\"mcp\",\"payload\":"
            "{\"jsonrpc\":\"2.0\",\"id\":%s,\"result\":{\"tools\":["
            "{\"name\":\"self.get_device_status\",\"description\":\"获取设备室内温湿度、电量和音量\","
            "\"inputSchema\":{\"type\":\"object\",\"properties\":{}}},"
            "{\"name\":\"self.audio_speaker.set_volume\",\"description\":\"设置扬声器音量(0-100)\","
            "\"inputSchema\":{\"type\":\"object\",\"properties\":{\"volume\":{\"type\":\"integer\",\"minimum\":0,\"maximum\":100}},\"required\":[\"volume\"]}},"
            "{\"name\":\"self.weather.set_city\",\"description\":\"切换天气城市，支持列表外城市。用市县全名如佛山市，同名加英文逗号及省份如朝阳市,辽宁。异步排队，须读取天气缓存核对城市后再确认成功。\","
            "\"inputSchema\":{\"type\":\"object\",\"properties\":{\"city\":{\"type\":\"string\"}},\"required\":[\"city\"]}}"
            ",{\"name\":\"self.pomodoro\",\"description\":\"控制本地后台番茄钟。start开始工作阶段，到时提醒并进入休息；cancel取消；status查询。只有工具成功才能告知已设置。重启不保留倒计时。\","
            "\"inputSchema\":{\"type\":\"object\",\"properties\":{\"action\":{\"type\":\"string\",\"enum\":[\"start\",\"cancel\",\"status\"]},\"duration_seconds\":{\"type\":\"integer\",\"minimum\":1,\"maximum\":7200}},\"required\":[\"action\"]}}"
            ",{\"name\":\"self.radio\",\"description\":\"控制网络电台。open打开页面；play按query台名播放(不填则续播)；prev上一台；next下一台；pause暂停；resume继续；stop停止；list查看本地台表；status查询。sleep按minutes设置15至120分钟后退出，后台有效；cancel_sleep取消定时；stop清除定时。仅工具成功后告知已设置。\","
            "\"inputSchema\":{\"type\":\"object\",\"properties\":{\"action\":{\"type\":\"string\",\"enum\":[\"open\",\"play\",\"prev\",\"next\",\"pause\",\"resume\",\"stop\",\"list\",\"status\",\"sleep\",\"cancel_sleep\"]},\"query\":{\"type\":\"string\"},\"minutes\":{\"type\":\"integer\",\"minimum\":15,\"maximum\":120}},\"required\":[\"action\"]}}"
            ",{\"name\":\"self.music\",\"description\":\"控制本地TF卡音乐播放。play按歌名、歌手或专辑关键词匹配最多128首本地歌曲(query必填，可组合歌手和歌名)，若返回多首候选请询问用户；random随机播放；pause暂停；resume继续；next下一首；loop_single单曲循环；loop_list列表循环；stop停止。\","
            "\"inputSchema\":{\"type\":\"object\",\"properties\":{\"action\":{\"type\":\"string\",\"enum\":[\"play\",\"random\",\"pause\",\"resume\",\"next\",\"loop_single\",\"loop_list\",\"stop\"]},\"query\":{\"type\":\"string\"}},\"required\":[\"action\"]}}"
            ",{\"name\":\"self.weather.get_current\",\"description\":\"读取天气时钟缓存的城市、天气及获取时间。过期或无数据须如实说明。\","
            "\"inputSchema\":{\"type\":\"object\",\"properties\":{}}}"
            ",{\"name\":\"self.alarm\",\"description\":\"管理本地闹钟。add新增(需hour/minute，repeat可选once/daily/weekdays/weekends，label可选)；list查看；toggle开关；delete删除(按id或hour/minute)。\","
            "\"inputSchema\":{\"type\":\"object\",\"properties\":{\"action\":{\"type\":\"string\",\"enum\":[\"add\",\"list\",\"toggle\",\"delete\"]},\"id\":{\"type\":\"integer\"},\"hour\":{\"type\":\"integer\",\"minimum\":0,\"maximum\":23},\"minute\":{\"type\":\"integer\",\"minimum\":0,\"maximum\":59},\"repeat\":{\"type\":\"string\",\"enum\":[\"once\",\"daily\",\"weekdays\",\"weekends\"]},\"label\":{\"type\":\"string\"}},\"required\":[\"action\"]}}"
            ",{\"name\":\"self.memo\",\"description\":\"管理本地备忘录/待办。add新增(text必填，pinned可选)；list查看；done切换完成状态；delete删除(按id或关键词text)；clear_done清空已完成。\","
            "\"inputSchema\":{\"type\":\"object\",\"properties\":{\"action\":{\"type\":\"string\",\"enum\":[\"add\",\"list\",\"done\",\"delete\",\"clear_done\"]},\"id\":{\"type\":\"integer\"},\"text\":{\"type\":\"string\"},\"pinned\":{\"type\":\"boolean\"}},\"required\":[\"action\"]}}"
            "]}}}",
            session_id, id_raw);
        has_reply = n > 0 && static_cast<size_t>(n) < reply_cap;
        return true;
    }

    if (eq(method, "tools/call")) {
        int params = doc->field(payload, "params");
        char tool_name[64]{};
        if (params < 0 || !doc->str(doc->field(params, "name"), tool_name, sizeof(tool_name))) {
            int n = std::snprintf(
                reply, reply_cap,
                "{\"session_id\":\"%s\",\"type\":\"mcp\",\"payload\":"
                "{\"jsonrpc\":\"2.0\",\"id\":%s,\"error\":{\"code\":-32602,\"message\":\"missing tool name\"}}}",
                session_id, id_raw);
            has_reply = n > 0 && static_cast<size_t>(n) < reply_cap;
            return true;
        }
        int args = doc->field(params, "arguments");
        char result_text[320]{};
        bool is_error = false;

        if (eq(tool_name, "self.get_device_status")) {
            XiaozhiDeviceStatus st = host.get_status ? host.get_status(host.user) : XiaozhiDeviceStatus{};
            if (st.sensor_valid) {
                std::snprintf(result_text, sizeof(result_text),
                              "{\"sensor_available\":true,\"temperature_c\":%.1f,\"humidity_percent\":%.0f,"
                              "\"battery_percent\":%d,\"volume_percent\":%d}",
                              double(st.temperature), double(st.humidity), st.battery, st.volume);
            } else {
                std::snprintf(result_text, sizeof(result_text),
                              "{\"sensor_available\":false,\"battery_percent\":%d,\"volume_percent\":%d}",
                              st.battery, st.volume);
            }
        } else if (eq(tool_name, "self.audio_speaker.set_volume")) {
            int vol = -1;
            if (args >= 0 && doc->integer(doc->field(args, "volume"), vol) && vol >= 0 && vol <= 100 &&
                host.set_volume && host.set_volume(host.user, vol)) {
                std::snprintf(result_text, sizeof(result_text), "{\"volume_percent\":%d}", vol);
            } else {
                std::snprintf(result_text, sizeof(result_text), "invalid volume");
                is_error = true;
            }
        } else if (eq(tool_name, "self.pomodoro")) {
            char action[16]{};
            int seconds = 0;
            bool valid = args >= 0 && doc->str(doc->field(args, "action"), action, sizeof(action));
            if (valid && eq(action, "start")) {
                valid = doc->integer(doc->field(args, "duration_seconds"), seconds) && seconds >= 1 && seconds <= 7200;
            } else if (valid) {
                valid = eq(action, "cancel") || eq(action, "status");
            }
            is_error = !valid || !host.pomodoro ||
                       !host.pomodoro(host.user, action, static_cast<uint32_t>(seconds), result_text, sizeof(result_text));
            if (is_error && !result_text[0]) std::snprintf(result_text, sizeof(result_text), "pomodoro command failed");
        } else if (eq(tool_name, "self.weather.get_current")) {
            is_error = !host.get_weather || !host.get_weather(host.user, result_text, sizeof(result_text));
            if (is_error && !result_text[0]) std::snprintf(result_text, sizeof(result_text), "天气时钟数据不可用，请先打开天气时钟并同步天气");
        } else if (eq(tool_name, "self.weather.set_city")) {
            char city[96]{};
            if (args >= 0 && doc->str(doc->field(args, "city"), city, sizeof(city)) &&
                host.set_city && host.set_city(host.user, city, result_text, sizeof(result_text))) {
                is_error = false;
            } else {
                if (!result_text[0]) std::snprintf(result_text, sizeof(result_text), "unsupported city");
                is_error = true;
            }
        } else if (eq(tool_name, "self.radio")) {
            char action[24]{}, query[128]{};
            bool valid = args >= 0 && doc->str(doc->field(args,"action"),action,sizeof(action));
            if (valid) (void)doc->str(doc->field(args,"query"),query,sizeof(query));
            valid = valid && (eq(action,"open") || eq(action,"play") || eq(action,"prev") || eq(action,"next") ||
                eq(action,"pause") || eq(action,"resume") || eq(action,"stop") || eq(action,"list") || eq(action,"status") || eq(action,"sleep") || eq(action,"cancel_sleep"));
            if(valid && eq(action,"sleep")) {
                int minutes=0;
                valid=doc->integer(doc->field(args,"minutes"),minutes) && minutes>=15 && minutes<=120;
                if(valid)std::snprintf(query,sizeof(query),"%d",minutes);
            }
            is_error = !valid || !host.radio || !host.radio(host.user,action,query,result_text,sizeof(result_text));
            if (is_error && !result_text[0]) std::snprintf(result_text,sizeof(result_text),"radio command failed");
        } else if (eq(tool_name, "self.music")) {
            char action[24]{};
            char query[128]{};
            bool valid = args >= 0 && doc->str(doc->field(args, "action"), action, sizeof(action));
            if (valid) {
                (void)doc->str(doc->field(args, "query"), query, sizeof(query));
                if (eq(action, "play")) {
                    valid = query[0] != '\0';
                } else {
                    valid = eq(action, "random") || eq(action, "pause") || eq(action, "resume") ||
                            eq(action, "next") || eq(action, "loop_single") ||
                            eq(action, "loop_list") || eq(action, "stop");
                }
            }
            is_error = !valid || !host.music ||
                       !host.music(host.user, action, query, result_text, sizeof(result_text));
            if (is_error && !result_text[0]) std::snprintf(result_text, sizeof(result_text), "music command failed");
        } else if (eq(tool_name, "self.alarm")) {
            char action[16]{};
            char repeat[16]{};
            char label[32]{};
            int id = -1, hour = -1, minute = -1;
            bool valid = args >= 0 && doc->str(doc->field(args, "action"), action, sizeof(action));
            if (valid) {
                (void)doc->integer(doc->field(args, "id"), id);
                (void)doc->integer(doc->field(args, "hour"), hour);
                (void)doc->integer(doc->field(args, "minute"), minute);
                (void)doc->str(doc->field(args, "repeat"), repeat, sizeof(repeat));
                (void)doc->str(doc->field(args, "label"), label, sizeof(label));
                valid = eq(action, "add") || eq(action, "list") ||
                        eq(action, "toggle") || eq(action, "delete");
            }
            is_error = !valid || !host.alarm ||
                       !host.alarm(host.user, action, id, hour, minute, repeat, label,
                                   result_text, sizeof(result_text));
            if (is_error && !result_text[0]) std::snprintf(result_text, sizeof(result_text), "alarm command failed");
        } else if (eq(tool_name, "self.memo")) {
            char action[16]{};
            char text[128]{};
            char pin_raw[12]{};
            int id = -1;
            bool pinned = false;
            bool valid = args >= 0 && doc->str(doc->field(args, "action"), action, sizeof(action));
            if (valid) {
                (void)doc->integer(doc->field(args, "id"), id);
                (void)doc->str(doc->field(args, "text"), text, sizeof(text));
                if (doc->raw_token(doc->field(args, "pinned"), pin_raw, sizeof(pin_raw))) {
                    pinned = eq(pin_raw, "true") || eq(pin_raw, "1");
                }
                valid = eq(action, "add") || eq(action, "list") || eq(action, "done") ||
                        eq(action, "delete") || eq(action, "clear_done");
            }
            is_error = !valid || !host.memo ||
                       !host.memo(host.user, action, id, text, pinned,
                                  result_text, sizeof(result_text));
            if (is_error && !result_text[0]) std::snprintf(result_text, sizeof(result_text), "memo command failed");
        } else {
            int n = std::snprintf(
                reply, reply_cap,
                "{\"session_id\":\"%s\",\"type\":\"mcp\",\"payload\":"
                "{\"jsonrpc\":\"2.0\",\"id\":%s,\"error\":{\"code\":-32601,\"message\":\"unknown tool\"}}}",
                session_id, id_raw);
            has_reply = n > 0 && static_cast<size_t>(n) < reply_cap;
            return true;
        }

        char escaped[512]{};
        json_escape(result_text, escaped, sizeof(escaped));
        int n = std::snprintf(
            reply, reply_cap,
            "{\"session_id\":\"%s\",\"type\":\"mcp\",\"payload\":"
            "{\"jsonrpc\":\"2.0\",\"id\":%s,\"result\":"
            "{\"content\":[{\"type\":\"text\",\"text\":\"%s\"}],\"isError\":%s}}}",
            session_id, id_raw, escaped, is_error ? "true" : "false");
        has_reply = n > 0 && static_cast<size_t>(n) < reply_cap;
        return true;
    }

    int n = std::snprintf(
        reply, reply_cap,
        "{\"session_id\":\"%s\",\"type\":\"mcp\",\"payload\":"
        "{\"jsonrpc\":\"2.0\",\"id\":%s,\"error\":{\"code\":-32601,\"message\":\"method not found\"}}}",
        session_id, id_raw);
    has_reply = n > 0 && static_cast<size_t>(n) < reply_cap;
    return true;
}

size_t xiaozhi_progressive_subtitle(const char *text, uint32_t elapsed_ms,
                                    uint32_t char_interval_ms,
                                    char *out, size_t out_cap) {
    if (!out || out_cap == 0) return 0;
    out[0] = '\0';
    if (!text || !text[0]) return 0;
    size_t max_chars = char_interval_ms > 0 ? (1u + elapsed_ms / char_interval_ms) : 1024u;
    size_t bytes = 0, chars = 0;
    while (text[bytes] && chars < max_chars) {
        size_t step = utf8_char_len(text + bytes);
        if (bytes + step >= out_cap) break;
        std::memcpy(out + bytes, text + bytes, step);
        bytes += step;
        ++chars;
    }
    out[bytes] = '\0';
    return bytes;
}

bool xiaozhi_city_matches(const char *requested, const char *supported) {
    if (!requested || !supported || !supported[0]) return false;
    size_t n = std::strlen(supported);
    return std::strcmp(requested, supported) == 0 ||
           (std::strncmp(requested, supported, n) == 0 && std::strcmp(requested + n, "市") == 0);
}

bool xiaozhi_user_requested_exit(const char *text) {
    if (!text || text[0] == '\0') return false;
    static constexpr const char *kExplicitExitPhrases[] = {
        "关闭小智", "停止小智", "退出小智", "结束小智",
        "关闭对话", "停止对话", "退出对话", "结束对话",
    };
    for (const char *phrase : kExplicitExitPhrases) {
        if (std::strstr(text, phrase)) return true;
    }
    static constexpr const char *kStandaloneExitCommands[] = {
        "关闭", "关闭。", "关闭！", "关闭？",
        "停止", "停止。", "停止！", "停止？",
        "退出", "退出。", "退出！", "退出？",
        "结束", "结束。", "结束！", "结束？",
        "退下", "退下。", "退下！", "退下？",
        "退下吧", "退下吧。", "退下吧！", "退下吧？",
        "你退下吧", "你退下吧。", "你退下吧！", "你退下吧？",
    };
    for (const char *cmd : kStandaloneExitCommands) {
        if (std::strcmp(text, cmd) == 0) return true;
    }
    return false;
}

size_t xiaozhi_resample_mono(const int16_t *in, size_t in_samples, int in_rate,
                             int16_t *out, size_t out_cap, int out_rate) {
    if (!in || !out || in_samples == 0 || out_cap == 0 || in_rate <= 0 || out_rate <= 0) return 0;
    if (in_rate == out_rate) {
        size_t n = std::min(in_samples, out_cap);
        std::memcpy(out, in, n * sizeof(int16_t));
        return n;
    }
    uint64_t expected = (static_cast<uint64_t>(in_samples) * static_cast<uint64_t>(out_rate)) /
                        static_cast<uint64_t>(in_rate);
    size_t out_n = static_cast<size_t>(std::min<uint64_t>(expected, out_cap));
    for (size_t i = 0; i < out_n; ++i) {
        uint64_t pos_fp = (static_cast<uint64_t>(i) * static_cast<uint64_t>(in_rate) << 16) /
                          static_cast<uint64_t>(out_rate);
        size_t idx = static_cast<size_t>(pos_fp >> 16);
        uint32_t frac = static_cast<uint32_t>(pos_fp & 0xFFFF);
        int32_t s0 = in[std::min(idx, in_samples - 1)];
        int32_t s1 = in[std::min(idx + 1, in_samples - 1)];
        out[i] = static_cast<int16_t>(s0 + (((s1 - s0) * static_cast<int32_t>(frac)) >> 16));
    }
    return out_n;
}

} // namespace weather_clock
