#pragma once
#include <cstddef>
#include <cstdint>

namespace weather_clock {

enum class XiaozhiState : uint8_t {
    Inactive = 0,
    NoMic,
    WaitingForWifi,
    Activating,
    Binding,
    Ready,
    Connecting,
    Listening,
    Speaking,
    Error,
};

enum class XiaozhiEmotion : uint8_t {
    Neutral = 0,
    Happy,
    Sad,
    Angry,
    Surprised,
    Thinking,
    Sleepy,
    Cool,
};

struct XiaozhiView {
    XiaozhiState state = XiaozhiState::Inactive;
    char status[40] = "小智准备中";
    char detail[192] = "按确认键开始对话";
    char binding_code[24]{};
    char emotion[24]{};
    uint32_t now_ms = 0;
    uint32_t detail_since_ms = 0;
};

struct XiaozhiActivationResult {
    bool ok = false;
    bool binding_required = false;
    char binding_code[24]{};
    char message[160]{};
    char challenge[128]{};
    char ws_url[256]{};
    char ws_token[256]{};
    int ws_version = 1;
};

enum class XiaozhiEventType : uint8_t {
    Unknown = 0,
    TtsStart,
    TtsStop,
    TtsSentenceStart,
    Stt,
    LlmEmotion,
    Mcp,
};

struct XiaozhiEvent {
    XiaozhiEventType type = XiaozhiEventType::Unknown;
    char text[192]{};
    char emotion[24]{};
};

struct XiaozhiDeviceStatus {
    bool sensor_valid = false;
    float temperature = 0.0f;
    float humidity = 0.0f;
    int battery = -1;
    int volume = 0;
};

struct XiaozhiMcpHost {
    void *user = nullptr;
    XiaozhiDeviceStatus (*get_status)(void *user) = nullptr;
    bool (*set_volume)(void *user, int volume_percent) = nullptr;
    bool (*pomodoro)(void *user, const char *action, uint32_t seconds, char *reply, size_t cap) = nullptr;
    bool (*set_city)(void *user, const char *city, char *reply, size_t reply_cap) = nullptr;
    bool (*get_weather)(void *user, char *reply, size_t reply_cap) = nullptr;
    bool (*radio)(void *user, const char *action, const char *query, char *reply, size_t cap) = nullptr;
    bool (*music)(void *user, const char *action, const char *query, char *reply, size_t cap) = nullptr;
    bool (*alarm)(void *user, const char *action, int id, int hour, int minute,
                  const char *repeat, const char *label, char *reply, size_t cap) = nullptr;
    bool (*memo)(void *user, const char *action, int id, const char *text,
                 bool pinned, char *reply, size_t cap) = nullptr;
};

// Pure protocol helpers (host-testable, zero ESP-IDF/LVGL dependencies).
XiaozhiEmotion xiaozhi_face_emotion(XiaozhiState state, const char *emotion);

bool xiaozhi_parse_ws_url(const char *url,
                          bool &secure,
                          char *host, size_t host_cap,
                          int &port,
                          char *path, size_t path_cap);

bool xiaozhi_parse_activation_response(const char *json, size_t len, XiaozhiActivationResult &out);

bool xiaozhi_parse_server_hello(const char *json, size_t len,
                                char *session_id, size_t session_id_cap,
                                int &output_sample_rate);

bool xiaozhi_parse_incoming_event(const char *json, size_t len, XiaozhiEvent &out);

void xiaozhi_format_ws_headers(char *out, size_t cap, int version,
                               const char *device_id, const char *client_id);
void xiaozhi_format_ws_auth(char *out, size_t cap, const char *token);
void xiaozhi_format_client_hello(char *out, size_t cap, int version);
void xiaozhi_format_listen_start(char *out, size_t cap, const char *session_id);
void xiaozhi_format_listen_stop(char *out, size_t cap, const char *session_id);
void xiaozhi_format_abort(char *out, size_t cap, const char *session_id, const char *reason);

size_t xiaozhi_audio_header_size(int version);
bool xiaozhi_audio_payload_range(int version, const uint8_t *frame, size_t frame_len,
                                 size_t &offset, size_t &payload_len);
bool xiaozhi_pack_audio_frame(int version, const uint8_t *opus, size_t opus_len,
                              uint8_t *out, size_t out_cap, size_t &out_len);

// Handles MCP JSON-RPC envelopes over Xiaozhi WebSocket.
// Returns true if the message was an MCP message; sets has_reply if `reply` should be sent.
bool xiaozhi_handle_mcp_message(const char *json, size_t len,
                                const char *session_id,
                                const XiaozhiMcpHost &host,
                                char *reply, size_t reply_cap,
                                bool &has_reply);

// Progressive UTF-8 subtitle reveal (returns number of bytes written to out).
size_t xiaozhi_progressive_subtitle(const char *text, uint32_t elapsed_ms,
                                    uint32_t char_interval_ms,
                                    char *out, size_t out_cap);

// Returns true if the recognized user utterance asks to exit/close Xiaozhi.
bool xiaozhi_user_requested_exit(const char *text);
// Exact supported city, optionally followed by the Chinese city suffix.
bool xiaozhi_city_matches(const char *requested, const char *supported);

// Lightweight mono linear resampler (e.g. 24000 Hz -> 16000 Hz).
size_t xiaozhi_resample_mono(const int16_t *in, size_t in_samples, int in_rate,
                             int16_t *out, size_t out_cap, int out_rate);

} // namespace weather_clock
