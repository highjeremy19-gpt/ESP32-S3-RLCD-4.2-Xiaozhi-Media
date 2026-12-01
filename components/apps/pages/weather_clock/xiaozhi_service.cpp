#include "xiaozhi_session.h"
#include "xiaozhi_service.h"
#include "xiaozhi_idle_policy.h"
#include "xiaozhi_voice.h"

extern "C" {
#include "os_app_api.h"
#include "../music_control.h"
#include "radio_service.h"
#include "../radio_app.h"
extern const uint8_t _binary_popup_pcm_start[];
extern const uint8_t _binary_popup_pcm_end[];
}

#include "esp_app_desc.h"
#include "esp_chip_info.h"
#include "esp_crt_bundle.h"
#include "esp_flash.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_opus_dec.h"
#include "esp_opus_enc.h"
#include "esp_pm.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_transport.h"
#include "esp_transport_ssl.h"
#include "esp_transport_tcp.h"
#include "esp_transport_ws.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>

namespace weather_clock {
namespace {

constexpr const char *kTag = "XiaozhiSvc";
constexpr const char *kNvsNs = "xiaozhi";
constexpr const char *kActivationUrl = "https://api.tenclass.net/xiaozhi/ota/";
constexpr const char *kUserAgent = "LinTOS-RLCD-4.2/xiaozhi";
constexpr int kSampleRate = 16000;
constexpr size_t kOpusFrameSamples = 960; // 60ms @ 16kHz
constexpr uint32_t kTaskStackBytes = 48 * 1024; // PSRAM stack; Opus SILK + TLS need generous headroom
constexpr uint32_t kHttpTimeoutMs = 12000;
constexpr uint32_t kWsTimeoutMs = 10000;
constexpr uint32_t kIdleTimeoutMs = 30000;
constexpr uint32_t kUserSubtitleHoldMs = 2200;
constexpr uint32_t kEmptyReplyContinuationMs = 12000;
constexpr uint32_t kExitReplyTimeoutMs = 15000;

struct ConfigState {
    bool loaded = false;
    bool has_ws = false;
    bool dirty_save = false;
    bool dirty_clear = false;
    char client_id[40]{};
    char ws_url[256]{};
    char ws_token[256]{};
    int ws_version = 1;
};

struct SessionBuffers {
    char http_req[1536]{};
    char http_resp[4096]{};
    size_t http_resp_len = 0;
    char ws_in[4096]{};
    char mcp_out[4096]{};
    int16_t mic_stereo[kOpusFrameSamples * 2]{};
    int16_t mic_mono[kOpusFrameSamples]{};
    uint8_t opus_out[1536]{};
    uint8_t ws_frame[1600]{};
    int16_t dec_pcm[1440]{};      // up to 60ms @ 24kHz
    int16_t resamp_pcm[kOpusFrameSamples]{};
    int16_t play_stereo[kOpusFrameSamples * 2]{};
};

SemaphoreHandle_t s_mutex = nullptr;
XiaozhiMcpHost s_mcp_host{};
uint64_t s_radio_voice_focus=0, s_radio_notification_focus=0;
bool s_menu_paused = false; // Main-task only; workers use stop_requested.
bool s_resume_audio_pending = false;
ConfigState s_cfg{};
XiaozhiView s_view{};
uint32_t s_view_version = 1;

std::atomic<bool> s_page_active{false};
std::atomic<bool> s_task_running{false};
std::atomic<bool> s_stop_requested{false};
std::atomic<bool> s_interrupt_requested{false};
std::atomic<bool> s_conversation_requested{false};
std::atomic<bool> s_listen_shortcut_pending{false}; // Main task only, survives Wi-Fi connection.
std::atomic<bool> s_wake_triggered{false};
std::atomic<bool> s_wake_standby_pending{false};
std::atomic<bool> s_exit_app_requested{false};
std::atomic<bool> s_task_finished{false};
std::atomic<bool> s_notification_active{false};
std::atomic<int> s_pomodoro_navigation_command{0}; // 1=start, -1=cancel
std::atomic<bool> s_pomodoro_navigation_ready{false};
std::atomic<bool> s_music_playback_cancelled{false};
std::atomic<int> s_music_handoff_command{0}; // 1=start after reply, -1=cancel
std::atomic<uint32_t> s_next_activation_ms{0};
std::atomic<bool> s_activation_refresh_requested{false};

void start_task_if_idle(bool start_conversation);

TaskHandle_t s_task_handle = nullptr;
StackType_t *s_task_stack = nullptr;
// apps/linker.lf puts all libapps.a .bss into PSRAM; FreeRTOS TCB MUST be in internal DRAM.
StaticTask_t *s_task_tcb = nullptr;
uint32_t s_cached_flash_size = 16 * 1024 * 1024;

esp_pm_lock_handle_t s_pm_cpu_lock = nullptr;
esp_pm_lock_handle_t s_pm_sleep_lock = nullptr;

struct Lock {
    Lock() { if (s_mutex) xSemaphoreTake(s_mutex, portMAX_DELAY); }
    ~Lock() { if (s_mutex) xSemaphoreGive(s_mutex); }
};

void set_snapshot(XiaozhiState st, const char *status, const char *detail,
                  const char *binding_code = nullptr, const char *emotion = nullptr) {
    Lock lk;
    bool detail_changed = detail && std::strcmp(s_view.detail, detail) != 0;
    s_view.state = st;
    if (status) std::snprintf(s_view.status, sizeof(s_view.status), "%s", status);
    if (detail) std::snprintf(s_view.detail, sizeof(s_view.detail), "%s", detail);
    if (binding_code) std::snprintf(s_view.binding_code, sizeof(s_view.binding_code), "%s", binding_code);
    else if (st != XiaozhiState::Binding) s_view.binding_code[0] = '\0';
    if (emotion) std::snprintf(s_view.emotion, sizeof(s_view.emotion), "%s", emotion);
    if (detail_changed) s_view.detail_since_ms = os_millis();
    ++s_view_version;
}

void set_status_preserving_detail(XiaozhiState st, const char *status) {
    Lock lk;
    s_view.state = st;
    if (status) std::snprintf(s_view.status, sizeof(s_view.status), "%s", status);
    ++s_view_version;
}

void set_emotion(const char *emotion) {
    if (!emotion || !emotion[0]) return;
    Lock lk;
    if (std::strcmp(s_view.emotion, emotion) != 0) {
        std::snprintf(s_view.emotion, sizeof(s_view.emotion), "%s", emotion);
        ++s_view_version;
    }
}

void on_wake_word_detected() {
    if (!s_page_active.load(std::memory_order_acquire)) return;
    // Defer stop + session launch to the internal-RAM main task tick so we never
    // stop xz_det from inside itself or touch flash/MMU from a PSRAM stack.
    s_wake_triggered.store(true, std::memory_order_release);
}

void ensure_wake_word_standby() {
    if (s_menu_paused) return;
    if (s_pomodoro_navigation_ready.load()) return;
    if (s_notification_active.load()) return;
    if (!s_page_active.load(std::memory_order_acquire) || s_task_running.load(std::memory_order_acquire)) return;
    if (!audio_player_mic_available() || !wifi_manager_is_connected()) return;
    bool has_ws = false;
    {
        Lock lk;
        has_ws = s_cfg.has_ws;
    }
    if (!has_ws) return;
    if (radio_app_active() && !s_radio_voice_focus) {
        if (xiaozhi_voice_wake_active()) xiaozhi_voice_stop();
        set_snapshot(XiaozhiState::Ready, "后台电台播放中", "按确认键暂停电台并对话");
        return;
    }
    if (music_is_active_playback()) {
        if (xiaozhi_voice_wake_active()) xiaozhi_voice_stop();
        char title[96]{};
        char detail[160]{};
        if (music_get_current_title(title, sizeof(title))) {
            std::snprintf(detail, sizeof(detail), "正在播放：%s\n按确认键暂停音乐并对话", title);
        } else {
            std::snprintf(detail, sizeof(detail), "按确认键暂停音乐并对话");
        }
        set_snapshot(XiaozhiState::Ready, "后台播放音乐中", detail);
        return;
    }
    if (xiaozhi_voice_wake_active()) return;
    if (xiaozhi_voice_start_wake_word(on_wake_word_detected)) {
        set_snapshot(XiaozhiState::Ready, "等待唤醒词", "说「你好小智」或按确认键对话");
    } else {
        set_snapshot(XiaozhiState::Ready, "小智已就绪", "KEY 开始对话，BOOT 打开菜单");
    }
}

void format_device_mac(char *out, size_t cap) {
    uint8_t mac[6]{};
    if (esp_read_mac(mac, ESP_MAC_WIFI_STA) != ESP_OK) {
        std::snprintf(out, cap, "00:00:00:00:00:00");
        return;
    }
    std::snprintf(out, cap, "%02x:%02x:%02x:%02x:%02x:%02x",
                  mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}

void generate_uuid_v4(char *out, size_t cap) {
    uint8_t b[16]{};
    esp_fill_random(b, sizeof(b));
    b[6] = static_cast<uint8_t>((b[6] & 0x0F) | 0x40);
    b[8] = static_cast<uint8_t>((b[8] & 0x3F) | 0x80);
    std::snprintf(out, cap,
                  "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
                  b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7],
                  b[8], b[9], b[10], b[11], b[12], b[13], b[14], b[15]);
}

void acquire_perf_locks() {
    if (!s_pm_cpu_lock) {
        esp_pm_lock_create(ESP_PM_CPU_FREQ_MAX, 0, "xz_cpu", &s_pm_cpu_lock);
    }
    if (!s_pm_sleep_lock) {
        esp_pm_lock_create(ESP_PM_NO_LIGHT_SLEEP, 0, "xz_slp", &s_pm_sleep_lock);
    }
    if (s_pm_cpu_lock) esp_pm_lock_acquire(s_pm_cpu_lock);
    if (s_pm_sleep_lock) esp_pm_lock_acquire(s_pm_sleep_lock);
    wifi_manager_low_latency_begin();
}

void release_perf_locks() {
    wifi_manager_low_latency_end();
    if (s_pm_sleep_lock) esp_pm_lock_release(s_pm_sleep_lock);
    if (s_pm_cpu_lock) esp_pm_lock_release(s_pm_cpu_lock);
}

esp_err_t http_event_cb(esp_http_client_event_t *evt) {
    if (!evt || evt->event_id != HTTP_EVENT_ON_DATA || !evt->user_data || !evt->data || evt->data_len <= 0) {
        return ESP_OK;
    }
    auto *buf = static_cast<SessionBuffers *>(evt->user_data);
    size_t room = sizeof(buf->http_resp) - 1 - buf->http_resp_len;
    size_t n = std::min(room, static_cast<size_t>(evt->data_len));
    if (n > 0) {
        std::memcpy(buf->http_resp + buf->http_resp_len, evt->data, n);
        buf->http_resp_len += n;
        buf->http_resp[buf->http_resp_len] = '\0';
    }
    return ESP_OK;
}

bool perform_activation(SessionBuffers *buf) {
    char device_id[24]{};
    char client_id[40]{};
    format_device_mac(device_id, sizeof(device_id));
    {
        Lock lk;
        std::snprintf(client_id, sizeof(client_id), "%s", s_cfg.client_id);
    }
    uint32_t flash_size = s_cached_flash_size;
    esp_chip_info_t chip{};
    esp_chip_info(&chip);
    const esp_app_desc_t *app = esp_app_get_description();

    int req_len = std::snprintf(
        buf->http_req, sizeof(buf->http_req),
        "{\"version\":2,\"language\":\"zh-CN\",\"flash_size\":%lu,"
        "\"minimum_free_heap_size\":\"%lu\",\"mac_address\":\"%s\",\"uuid\":\"%s\","
        "\"chip_model_name\":\"esp32s3\",\"chip_info\":{\"model\":%d,\"cores\":%d,\"revision\":%d,\"features\":%lu},"
        "\"application\":{\"name\":\"%s\",\"version\":\"%s\",\"compile_time\":\"%sT%sZ\",\"idf_version\":\"%s\"},"
        "\"ota\":{\"label\":\"factory\"},\"display\":{\"monochrome\":true,\"width\":400,\"height\":300},"
        "\"board\":{\"type\":\"wifi\",\"name\":\"s3-rlcd-4.2\",\"mac\":\"%s\"}}",
        static_cast<unsigned long>(flash_size),
        static_cast<unsigned long>(esp_get_minimum_free_heap_size()),
        device_id, client_id,
        static_cast<int>(chip.model), static_cast<int>(chip.cores),
        static_cast<int>(chip.revision), static_cast<unsigned long>(chip.features),
        app ? app->project_name : "LinTOS",
        app ? app->version : "1.0",
        app ? app->date : __DATE__,
        app ? app->time : __TIME__,
        app ? app->idf_ver : "6.0",
        device_id);
    if (req_len <= 0 || static_cast<size_t>(req_len) >= sizeof(buf->http_req)) return false;

    buf->http_resp_len = 0;
    buf->http_resp[0] = '\0';

    esp_http_client_config_t cfg{};
    cfg.url = kActivationUrl;
    cfg.method = HTTP_METHOD_POST;
    cfg.timeout_ms = kHttpTimeoutMs;
    cfg.event_handler = http_event_cb;
    cfg.user_data = buf;
    cfg.crt_bundle_attach = esp_crt_bundle_attach;

    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (!client) return false;
    esp_http_client_set_header(client, "Content-Type", "application/json");
    esp_http_client_set_header(client, "Accept-Language", "zh-CN");
    esp_http_client_set_header(client, "User-Agent", kUserAgent);
    esp_http_client_set_header(client, "Activation-Version", "1");
    esp_http_client_set_header(client, "Device-Id", device_id);
    esp_http_client_set_header(client, "Client-Id", client_id);
    esp_http_client_set_post_field(client, buf->http_req, req_len);

    esp_err_t err = esp_http_client_perform(client);
    int status = esp_http_client_get_status_code(client);
    esp_http_client_cleanup(client);

    ESP_LOGI(kTag, "activation status=%d err=%s len=%u",
             status, esp_err_to_name(err), static_cast<unsigned>(buf->http_resp_len));
    if (err != ESP_OK || status != 200 || buf->http_resp_len == 0) {
        s_next_activation_ms.store(os_millis() + 12000u, std::memory_order_release);
        XiaozhiState cur_st;
        {
            Lock lk;
            cur_st = s_view.state;
        }
        if (cur_st != XiaozhiState::Binding) {
            char msg[96]{};
            if (err != ESP_OK) {
                std::snprintf(msg, sizeof(msg), "激活请求失败(%s)，稍后重试", esp_err_to_name(err));
            } else {
                std::snprintf(msg, sizeof(msg), "激活服务返回 HTTP %d，稍后重试", status);
            }
            set_snapshot(XiaozhiState::Error, "激活请求失败", msg);
        }
        return false;
    }

    XiaozhiActivationResult res{};
    if (!xiaozhi_parse_activation_response(buf->http_resp, buf->http_resp_len, res)) {
        s_next_activation_ms.store(os_millis() + 12000u, std::memory_order_release);
        ESP_LOGW(kTag, "activation parse failed: %.160s", buf->http_resp);
        set_snapshot(XiaozhiState::Error, "激活响应无效", "按确认键重试");
        return false;
    }
    if (res.binding_required) {
        s_next_activation_ms.store(os_millis() + 10000u, std::memory_order_release);
        set_snapshot(XiaozhiState::Binding, "请绑定设备",
                     res.message[0] ? res.message : "请在小智控制台输入绑定 ID",
                     res.binding_code);
        return false;
    }
    {
        Lock lk;
        std::snprintf(s_cfg.ws_url, sizeof(s_cfg.ws_url), "%s", res.ws_url);
        std::snprintf(s_cfg.ws_token, sizeof(s_cfg.ws_token), "%s", res.ws_token);
        s_cfg.ws_version = res.ws_version;
        s_cfg.has_ws = true;
        s_cfg.dirty_save = true;
        s_cfg.dirty_clear = false;
    }
    s_next_activation_ms.store(0, std::memory_order_release);
    set_snapshot(XiaozhiState::Ready, "设备已绑定", "正在启动语音唤醒...");
    return true;
}

bool ws_send_text(esp_transport_handle_t ws, const char *text) {
    if (!ws || !text) return false;
    return esp_transport_ws_send_raw(
               ws,
               static_cast<ws_transport_opcodes_t>(WS_TRANSPORT_OPCODES_FIN | WS_TRANSPORT_OPCODES_TEXT),
               text, static_cast<int>(std::strlen(text)), kWsTimeoutMs) >= 0;
}

void feed_pcm_blocking(const int16_t *mono, size_t samples, int16_t *stereo_buf) {
    for (size_t i = 0; i < samples; ++i) {
        stereo_buf[i * 2] = mono[i];
        stereo_buf[i * 2 + 1] = mono[i];
    }
    size_t offset = 0;
    while (offset < samples && !s_stop_requested.load() && !s_interrupt_requested.load()) {
        size_t sent = audio_player_feed_pcm(stereo_buf + offset * 2, samples - offset, kSampleRate);
        if (sent == 0) {
            if (audio_player_is_muted()) break;
            vTaskDelay(pdMS_TO_TICKS(10));
            continue;
        }
        offset += sent;
    }
}

void play_wake_prompt(SessionBuffers *buf) {
    if (!buf || s_stop_requested.load() || audio_player_is_muted() || audio_player_get_volume() <= 0) {
        return;
    }
    size_t pcm_bytes = static_cast<size_t>(_binary_popup_pcm_end - _binary_popup_pcm_start);
    if (pcm_bytes < sizeof(int16_t) || (pcm_bytes % sizeof(int16_t)) != 0) return;
    const auto *pcm = reinterpret_cast<const int16_t *>(_binary_popup_pcm_start);
    size_t total_samples = pcm_bytes / sizeof(int16_t);
    size_t offset = 0;
    while (offset < total_samples && !s_stop_requested.load() && !s_interrupt_requested.load()) {
        size_t chunk = std::min(kOpusFrameSamples, total_samples - offset);
        feed_pcm_blocking(pcm + offset, chunk, buf->play_stereo);
        offset += chunk;
    }
    uint32_t wait_start = os_millis();
    while (!s_stop_requested.load() && !audio_player_pcm_drained() &&
           uint32_t(os_millis() - wait_start) < 600u) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    if (!s_stop_requested.load()) vTaskDelay(pdMS_TO_TICKS(60));
}

void run_conversation(SessionBuffers *buf) {
    char url[256]{}, token[256]{}, client_id[40]{}, device_id[24]{};
    int version = 1;
    format_device_mac(device_id, sizeof(device_id));
    {
        Lock lk;
        std::snprintf(url, sizeof(url), "%s", s_cfg.ws_url);
        std::snprintf(token, sizeof(token), "%s", s_cfg.ws_token);
        std::snprintf(client_id, sizeof(client_id), "%s", s_cfg.client_id);
        version = s_cfg.ws_version;
    }

    bool secure = false;
    char host[128]{}, path[256]{};
    int port = 0;
    if (!xiaozhi_parse_ws_url(url, secure, host, sizeof(host), port, path, sizeof(path))) {
        set_snapshot(XiaozhiState::Error, "地址无效", "请在设备与绑定中重新获取激活信息");
        return;
    }

    set_snapshot(XiaozhiState::Connecting, "正在连接小智", "请稍候...");

    esp_transport_handle_t parent = secure ? esp_transport_ssl_init() : esp_transport_tcp_init();
    if (!parent) {
        set_snapshot(XiaozhiState::Error, "内存不足", "按确认键重试");
        return;
    }
    if (secure) {
        esp_transport_ssl_crt_bundle_attach(parent, esp_crt_bundle_attach);
    }
    esp_transport_handle_t ws = esp_transport_ws_init(parent);
    if (!ws) {
        esp_transport_destroy(parent);
        set_snapshot(XiaozhiState::Error, "连接初始化失败", "按确认键重试");
        return;
    }

    esp_transport_ws_config_t ws_config{};
    ws_config.propagate_control_frames = true;
    esp_transport_ws_set_config(ws, &ws_config);
    char headers[192]{};
    xiaozhi_format_ws_headers(headers, sizeof(headers), version, device_id, client_id);
    esp_transport_ws_set_path(ws, path);
    esp_transport_ws_set_user_agent(ws, kUserAgent);
    esp_transport_ws_set_headers(ws, headers);
    if (token[0]) {
        char auth[300]{};
        xiaozhi_format_ws_auth(auth, sizeof(auth), token);
        esp_transport_ws_set_auth(ws, auth);
    }

    int conn = esp_transport_connect(ws, host, port, kWsTimeoutMs);
    int upgrade = esp_transport_ws_get_upgrade_request_status(ws);
    if (conn != 0 || upgrade != 101) {
        ESP_LOGW(kTag, "ws connect failed: conn=%d status=%d", conn, upgrade);
        esp_transport_destroy(ws);
        esp_transport_destroy(parent);
        set_snapshot(XiaozhiState::Error, "连接小智失败", "按确认键重试");
        return;
    }

    // Handshake: send client hello and wait for server hello.
    char hello[256]{};
    xiaozhi_format_client_hello(hello, sizeof(hello), version);
    if (!ws_send_text(ws, hello)) {
        esp_transport_close(ws);
        esp_transport_destroy(ws);
        esp_transport_destroy(parent);
        set_snapshot(XiaozhiState::Error, "握手发送失败", "按确认键重试");
        return;
    }

    XiaozhiWsAssembler incoming(buf->ws_in, sizeof(buf->ws_in));
    auto read_message = [&](int timeout_ms) {
        int ready = esp_transport_poll_read(ws, timeout_ms);
        if (ready <= 0) return ready;
        char chunk[512];
        int r = esp_transport_read(ws, chunk, sizeof(chunk), timeout_ms);
        if (r < 0) return -1;
        int op = esp_transport_ws_get_read_opcode(ws);
        int payload = esp_transport_ws_get_read_payload_len(ws);
        if (op == WS_TRANSPORT_OPCODES_NONE) return 0; // Timeout, no new header.
        if (r == 0 && payload != 0) return 0; // Partial payload timed out.
        if (op == WS_TRANSPORT_OPCODES_PING) {
            int sent = esp_transport_ws_send_raw(ws,
                static_cast<ws_transport_opcodes_t>(WS_TRANSPORT_OPCODES_FIN | WS_TRANSPORT_OPCODES_PONG),
                chunk, r, timeout_ms);
            return sent == r ? 0 : -1;
        }
        return incoming.append(op, esp_transport_ws_get_fin_flag(ws),
                               static_cast<size_t>(payload), chunk, static_cast<size_t>(r));
    };
    char session_id[64]{};
    int output_rate = 16000;
    uint32_t deadline = os_millis() + kWsTimeoutMs;
    while (!s_stop_requested.load() && int32_t(deadline - os_millis()) > 0 && !session_id[0]) {
        int r = read_message(250);
        if (r == 1 && incoming.opcode() == WS_TRANSPORT_OPCODES_TEXT) {
            xiaozhi_parse_server_hello(buf->ws_in, incoming.size(), session_id, sizeof(session_id), output_rate);
        } else if (r < 0 || r == 2) {
            break;
        }
    }
    if (!session_id[0]) {
        esp_transport_close(ws);
        esp_transport_destroy(ws);
        esp_transport_destroy(parent);
        set_snapshot(XiaozhiState::Error, "服务握手超时", "按确认键重试");
        return;
    }

    // Initialize Opus encoder (16kHz mono 60ms) and decoder (server output_rate mono 60ms).
    esp_audio_enc_handle_t enc = nullptr;
    esp_audio_dec_handle_t dec = nullptr;

    esp_opus_enc_config_t enc_cfg = ESP_OPUS_ENC_CONFIG_DEFAULT();
    enc_cfg.sample_rate = ESP_AUDIO_SAMPLE_RATE_16K;
    enc_cfg.channel = ESP_AUDIO_MONO;
    enc_cfg.bits_per_sample = ESP_AUDIO_BIT16;
    enc_cfg.frame_duration = ESP_OPUS_ENC_FRAME_DURATION_60_MS;
    enc_cfg.bitrate = ESP_OPUS_BITRATE_AUTO;
    enc_cfg.application_mode = ESP_OPUS_ENC_APPLICATION_VOIP;
    enc_cfg.enable_dtx = false; // Keep sending silence frames so server VAD detects end-of-speech promptly
    enc_cfg.enable_vbr = true;

    esp_opus_dec_cfg_t dec_cfg = ESP_OPUS_DEC_CONFIG_DEFAULT();
    dec_cfg.sample_rate = output_rate;
    dec_cfg.channel = ESP_AUDIO_MONO;
    dec_cfg.frame_duration = ESP_OPUS_DEC_FRAME_DURATION_60_MS;

    bool codec_ok = esp_opus_enc_open(&enc_cfg, sizeof(enc_cfg), &enc) == ESP_AUDIO_ERR_OK &&
                    esp_opus_dec_open(&dec_cfg, sizeof(dec_cfg), &dec) == ESP_AUDIO_ERR_OK;
    int enc_in_sz = 0, enc_out_sz = 0;
    if (codec_ok) {
        codec_ok = esp_opus_enc_get_frame_size(enc, &enc_in_sz, &enc_out_sz) == ESP_AUDIO_ERR_OK &&
                   enc_in_sz == static_cast<int>(sizeof(buf->mic_mono)) &&
                   enc_out_sz > 0 && enc_out_sz <= static_cast<int>(sizeof(buf->opus_out));
        if (!codec_ok) {
            ESP_LOGE(kTag, "opus frame size mismatch: in=%d out=%d", enc_in_sz, enc_out_sz);
        }
    }
    if (!codec_ok) {
        if (enc) esp_opus_enc_close(enc);
        if (dec) esp_opus_dec_close(dec);
        esp_transport_close(ws);
        esp_transport_destroy(ws);
        esp_transport_destroy(parent);
        set_snapshot(XiaozhiState::Error, "音频编解码失败", "按确认键重试");
        return;
    }

    audio_player_stop_all();
    play_wake_prompt(buf);
    bool use_processed_voice = xiaozhi_voice_start_conversation();
    if (!use_processed_voice) {
        if (!xiaozhi_voice_stop()) {
            esp_opus_enc_close(enc);
            esp_opus_dec_close(dec);
            esp_transport_close(ws);
            esp_transport_destroy(ws);
            esp_transport_destroy(parent);
            set_snapshot(XiaozhiState::Error, "语音任务仍在退出", "请稍后重试");
            return;
        }
        if (audio_player_mic_start(kSampleRate) != 0) {
            esp_opus_enc_close(enc);
            esp_opus_dec_close(dec);
            esp_transport_close(ws);
            esp_transport_destroy(ws);
            esp_transport_destroy(parent);
            set_snapshot(XiaozhiState::NoMic, "麦克风启动失败", "请检查硬件连接");
            return;
        }
    }

    char ctrl_msg[160]{};
    xiaozhi_format_listen_start(ctrl_msg, sizeof(ctrl_msg), session_id);
    bool session_ok = ws_send_text(ws, ctrl_msg);

    XiaozhiReplyNavigation pomodoro_navigation;
    XiaozhiReplyNavigation music_handoff;
    bool server_speaking = false;
    bool tts_stop_pending = false;
    bool discard_tts_audio = false;
    bool peer_disconnected = false;
    bool turn_user_text_received = false;
    bool turn_assistant_text_received = false;
    bool turn_assistant_audio_received = false;
    bool empty_reply_continuation_pending = false;
    bool user_text_hold_set = false;
    bool exit_after_reply_requested = false;
    bool exit_reply_started = false;
    uint32_t tts_stop_ms = 0;
    uint32_t user_text_hold_until_ms = 0;
    uint32_t empty_reply_deadline_ms = 0;
    uint32_t exit_reply_deadline_ms = 0;
    uint32_t last_activity_ms = os_millis();
    uint32_t next_uplink_log_ms = last_activity_ms + 3000;
    uint32_t uplink_packets = 0;
    char pending_assistant_text[192]{};
    size_t mic_filled = 0;

    auto user_hold_active = [&](uint32_t now) {
        return user_text_hold_set && int32_t(user_text_hold_until_ms - now) > 0;
    };
    auto publish_pending_assistant = [&](uint32_t now) {
        if (user_hold_active(now)) return;
        user_text_hold_set = false;
        user_text_hold_until_ms = 0;
        if (pending_assistant_text[0]) {
            set_snapshot(xiaozhi_reply_state(server_speaking, tts_stop_pending),
                         server_speaking || tts_stop_pending ? "小智正在说话" : "正在聆听",
                         pending_assistant_text);
            pending_assistant_text[0] = '\0';
        }
    };
    uint32_t last_output_ms = 0;
    auto tts_settled = [&](uint32_t now) {
        bool drained = audio_player_pcm_drained();
        if (!drained) last_output_ms = now;
        return xiaozhi_playback_settled(now, tts_stop_ms, last_output_ms, drained);
    };

    if (session_ok) {
        set_snapshot(XiaozhiState::Listening, "正在聆听", "请直接说话，KEY 重新聆听");
    }

    while (session_ok && !s_stop_requested.load() && s_page_active.load()) {
        uint32_t now_ms = os_millis();
        int navigation_command = s_pomodoro_navigation_command.exchange(0);
        if (navigation_command > 0) pomodoro_navigation.request(now_ms);
        else if (navigation_command < 0) pomodoro_navigation.cancel();
        if (pomodoro_navigation.ready(now_ms, tts_stop_pending || peer_disconnected, tts_settled(now_ms))) {
            s_pomodoro_navigation_ready.store(true);
            break;
        }
        int music_cmd = s_music_handoff_command.exchange(0);
        if (music_cmd > 0) music_handoff.request(now_ms);
        else if (music_cmd < 0) music_handoff.cancel();
        if (music_handoff.ready(now_ms, tts_stop_pending || peer_disconnected, tts_settled(now_ms))) {
            ESP_LOGI(kTag, "music handoff reply settled; releasing audio for playback");
            break;
        }
        if (int32_t(now_ms - last_activity_ms) >= static_cast<int32_t>(kIdleTimeoutMs)) {
            ESP_LOGI(kTag, "conversation idle timeout");
            break;
        }
        if (empty_reply_continuation_pending && int32_t(now_ms - empty_reply_deadline_ms) >= 0) {
            ESP_LOGI(kTag, "empty reply continuation timeout; returning to wake standby");
            break;
        }
        publish_pending_assistant(now_ms);

        // KEY cancels this turn inside the live session, including silent listening.
        if (s_interrupt_requested.exchange(false)) {
            xiaozhi_format_abort(ctrl_msg, sizeof(ctrl_msg), session_id, "wake_word_detected");
            bool abort_ok = ws_send_text(ws, ctrl_msg);
            audio_player_flush_pcm();
            (void)esp_opus_dec_reset(dec);
            server_speaking = false;
            tts_stop_pending = false;
            discard_tts_audio = true;
            tts_stop_ms = 0;
            user_text_hold_set = false;
            user_text_hold_until_ms = 0;
            pending_assistant_text[0] = '\0';
            empty_reply_continuation_pending = false;
            turn_user_text_received = false;
            turn_assistant_text_received = false;
            turn_assistant_audio_received = false;
            exit_after_reply_requested = false;
            exit_reply_started = false;
            mic_filled = 0;
            if (use_processed_voice) {
                xiaozhi_voice_set_streaming(true);
            } else {
                (void)audio_player_mic_read(buf->mic_stereo, 256, 5);
            }
            xiaozhi_format_listen_start(ctrl_msg, sizeof(ctrl_msg), session_id);
            bool listen_ok = ws_send_text(ws, ctrl_msg);
            ESP_LOGI(kTag, "user interrupt: abort=%d listen=%d", abort_ok ? 1 : 0, listen_ok ? 1 : 0);
            set_snapshot(XiaozhiState::Listening, "已打断，正在聆听", "请继续说话");
            last_activity_ms = now_ms;
            if (!listen_ok) break;
        }

        // Voice-requested exit once farewell reply finishes (or peer closes / times out).
        if (exit_after_reply_requested && exit_reply_started &&
            (tts_stop_pending || peer_disconnected) && tts_settled(now_ms)) {
            ESP_LOGI(kTag, "farewell finished, requesting app exit");
            s_exit_app_requested.store(true, std::memory_order_release);
            break;
        }
        if (exit_after_reply_requested && int32_t(now_ms - exit_reply_deadline_ms) >= 0) {
            ESP_LOGW(kTag, "farewell timeout, requesting app exit");
            s_exit_app_requested.store(true, std::memory_order_release);
            break;
        }

        // Resume listening cleanly after TTS tail finishes draining, and send listen:start
        // for the next turn (matching weather-clock Xiaozhi protocol).
        if (!peer_disconnected && tts_stop_pending && tts_settled(now_ms)) {
            tts_stop_pending = false;
            server_speaking = false;
            discard_tts_audio = false;
            tts_stop_ms = 0;
            mic_filled = 0;
            if (use_processed_voice) {
                xiaozhi_voice_set_streaming(true);
            } else {
                (void)audio_player_mic_read(buf->mic_stereo, 256, 5);
            }
            xiaozhi_format_listen_start(ctrl_msg, sizeof(ctrl_msg), session_id);
            if (!ws_send_text(ws, ctrl_msg)) {
                ESP_LOGW(kTag, "failed to send next-turn listen:start");
                break;
            }
            bool empty_reply = turn_user_text_received &&
                               !turn_assistant_text_received &&
                               !turn_assistant_audio_received;
            turn_user_text_received = false;
            turn_assistant_text_received = false;
            turn_assistant_audio_received = false;
            last_activity_ms = os_millis();
            if (empty_reply) {
                empty_reply_continuation_pending = true;
                empty_reply_deadline_ms = last_activity_ms + kEmptyReplyContinuationMs;
                set_snapshot(XiaozhiState::Listening, "没有听完整", "请继续说，或重新说一遍");
            } else if (user_hold_active(last_activity_ms)) {
                set_status_preserving_detail(XiaozhiState::Listening, "正在聆听");
            } else {
                bool had_pending = pending_assistant_text[0] != '\0';
                publish_pending_assistant(last_activity_ms);
                if (!had_pending) {
                    set_snapshot(XiaozhiState::Listening, "正在聆听", "请继续说话 (按确认键结束)");
                }
            }
            ESP_LOGI(kTag, "listening resumed for next turn");
        }

        // 1. Uplink: drain available 60ms processed mono frames when server is not speaking.
        if (!peer_disconnected && !server_speaking && !tts_stop_pending) {
            for (int burst = 0; burst < 4; ++burst) {
                bool frame_ready = false;
                if (use_processed_voice) {
                    frame_ready = xiaozhi_voice_read_processed(buf->mic_mono, kOpusFrameSamples, 0);
                } else {
                    int want = static_cast<int>(kOpusFrameSamples - mic_filled);
                    int got = audio_player_mic_read(buf->mic_stereo, want, 10);
                    if (got > 0) {
                        for (int i = 0; i < got; ++i) {
                            buf->mic_mono[mic_filled + static_cast<size_t>(i)] = buf->mic_stereo[i * 2];
                        }
                        mic_filled += static_cast<size_t>(got);
                    }
                    if (mic_filled >= kOpusFrameSamples) {
                        mic_filled = 0;
                        frame_ready = true;
                    }
                }
                if (!frame_ready) break;
                esp_audio_enc_in_frame_t enc_in{};
                enc_in.buffer = reinterpret_cast<uint8_t *>(buf->mic_mono);
                enc_in.len = sizeof(buf->mic_mono);
                esp_audio_enc_out_frame_t enc_out{};
                enc_out.buffer = buf->opus_out;
                enc_out.len = static_cast<uint32_t>(enc_out_sz);
                if (esp_opus_enc_process(enc, &enc_in, &enc_out) == ESP_AUDIO_ERR_OK &&
                    enc_out.encoded_bytes > 0) {
                    size_t frame_len = 0;
                    if (xiaozhi_pack_audio_frame(version, buf->opus_out, enc_out.encoded_bytes,
                                                 buf->ws_frame, sizeof(buf->ws_frame), frame_len)) {
                        int sent = esp_transport_ws_send_raw(
                            ws,
                            static_cast<ws_transport_opcodes_t>(WS_TRANSPORT_OPCODES_FIN | WS_TRANSPORT_OPCODES_BINARY),
                            reinterpret_cast<const char *>(buf->ws_frame),
                            static_cast<int>(frame_len), kWsTimeoutMs);
                        if (sent < 0) {
                            ESP_LOGW(kTag, "ws audio send failed: %d", sent);
                            session_ok = false;
                            break;
                        }
                        ++uplink_packets;
                    }
                }
            }
            if (!session_ok) break;
            if (int32_t(os_millis() - next_uplink_log_ms) >= 0) {
                ESP_LOGI(kTag, "uplink opus packets=%lu", static_cast<unsigned long>(uplink_packets));
                next_uplink_log_ms = os_millis() + 3000;
            }
        }

        // 2. Poll incoming WebSocket frames (short timeout so uplink & interrupt stay responsive).
        int poll_res = peer_disconnected ? 0 : esp_transport_poll_read(ws, 10);
        if (poll_res > 0) {
            int message = read_message(200);
            int r = message == 1 ? static_cast<int>(incoming.size()) : message < 0 ? -1 : 0;
            if (r < 0) {
                if (exit_after_reply_requested) {
                    peer_disconnected = true;
                    ESP_LOGI(kTag, "peer closed after farewell; draining");
                } else {
                    ESP_LOGW(kTag, "ws read error: %d", r);
                    break;
                }
            } else if (message == 1 || message == 2) {
                int op = message == 2 ? WS_TRANSPORT_OPCODES_CLOSE : incoming.opcode();
                if (op == WS_TRANSPORT_OPCODES_CLOSE) {
                    if (exit_after_reply_requested) {
                        peer_disconnected = true;
                        ESP_LOGI(kTag, "ws closed by peer after farewell");
                    } else {
                        ESP_LOGI(kTag, "ws closed by peer");
                        break;
                    }
                } else if (op == WS_TRANSPORT_OPCODES_TEXT) {
                    buf->ws_in[r] = '\0';
                    last_activity_ms = os_millis();
                    bool has_mcp_reply = false;
                    if (xiaozhi_handle_mcp_message(buf->ws_in, static_cast<size_t>(r), session_id,
                                                   s_mcp_host, buf->mcp_out, sizeof(buf->mcp_out),
                                                   has_mcp_reply)) {
                        if (has_mcp_reply && !ws_send_text(ws, buf->mcp_out)) break;
                    } else {
                        XiaozhiEvent ev{};
                        if (xiaozhi_parse_incoming_event(buf->ws_in, static_cast<size_t>(r), ev)) {
                            switch (ev.type) {
                                case XiaozhiEventType::TtsStart:
                                    pomodoro_navigation.reply_started();
                                    music_handoff.reply_started();
                                    server_speaking = true;
                                    tts_stop_pending = false;
                                    discard_tts_audio = false;
                                    empty_reply_continuation_pending = false;
                                    exit_reply_started = exit_after_reply_requested;
                                    tts_stop_ms = 0;
                                    mic_filled = 0;
                                    if (use_processed_voice) xiaozhi_voice_set_streaming(false);
                                    ESP_LOGI(kTag, "TTS start");
                                    if (user_hold_active(last_activity_ms)) {
                                        set_status_preserving_detail(XiaozhiState::Speaking, "小智正在说话");
                                    } else {
                                        set_snapshot(XiaozhiState::Speaking, "小智正在说话", "按确认键可打断");
                                    }
                                    break;
                                case XiaozhiEventType::TtsStop:
                                    server_speaking = true;
                                    tts_stop_pending = true;
                                    tts_stop_ms = os_millis();
                                    ESP_LOGI(kTag, "TTS stop");
                                    break;
                                case XiaozhiEventType::TtsSentenceStart:
                                    pomodoro_navigation.reply_started();
                                    music_handoff.reply_started();
                                    server_speaking = true;
                                    tts_stop_pending = false;
                                    tts_stop_ms = 0;
                                    turn_assistant_text_received = true;
                                    empty_reply_continuation_pending = false;
                                    exit_reply_started = exit_after_reply_requested;
                                    ESP_LOGI(kTag, "assistant: %.120s", ev.text);
                                    if (user_hold_active(last_activity_ms)) {
                                        std::snprintf(pending_assistant_text, sizeof(pending_assistant_text),
                                                      "%s", ev.text);
                                    } else {
                                        set_snapshot(XiaozhiState::Speaking, "小智正在说话", ev.text);
                                    }
                                    break;
                                case XiaozhiEventType::Stt:
                                    ESP_LOGI(kTag, "STT: %.120s", ev.text);
                                    user_text_hold_until_ms = last_activity_ms + kUserSubtitleHoldMs;
                                    user_text_hold_set = true;
                                    pending_assistant_text[0] = '\0';
                                    turn_user_text_received = true;
                                    turn_assistant_text_received = false;
                                    turn_assistant_audio_received = false;
                                    empty_reply_continuation_pending = false;
                                    set_snapshot(XiaozhiState::Listening, "正在对话", ev.text);
                                    if (xiaozhi_user_requested_exit(ev.text)) {
                                        exit_after_reply_requested = true;
                                        exit_reply_started = false;
                                        exit_reply_deadline_ms = last_activity_ms + kExitReplyTimeoutMs;
                                        ESP_LOGI(kTag, "voice exit requested, waiting for farewell");
                                    }
                                    break;
                                case XiaozhiEventType::LlmEmotion:
                                    set_emotion(ev.emotion);
                                    break;
                                default:
                                    break;
                            }
                        }
                    }
                } else if (op == WS_TRANSPORT_OPCODES_BINARY) {
                    last_activity_ms = os_millis();
                    if (!discard_tts_audio) {
                        size_t off = 0, plen = 0;
                        if (xiaozhi_audio_payload_range(version,
                                                        reinterpret_cast<const uint8_t *>(buf->ws_in),
                                                        static_cast<size_t>(r), off, plen)) {
                            esp_audio_dec_in_raw_t in_raw{};
                            in_raw.buffer = reinterpret_cast<uint8_t *>(buf->ws_in) + off;
                            in_raw.len = static_cast<uint32_t>(plen);
                            esp_audio_dec_out_frame_t out_frm{};
                            out_frm.buffer = reinterpret_cast<uint8_t *>(buf->dec_pcm);
                            out_frm.len = sizeof(buf->dec_pcm);
                            esp_audio_dec_info_t info{};
                            if (esp_opus_dec_decode(dec, &in_raw, &out_frm, &info) == ESP_AUDIO_ERR_OK &&
                                out_frm.decoded_size > 0 && (out_frm.decoded_size % sizeof(int16_t)) == 0) {
                                size_t dec_samples = out_frm.decoded_size / sizeof(int16_t);
                                int src_rate = info.sample_rate > 0 ? static_cast<int>(info.sample_rate) : output_rate;
                                const int16_t *play_mono = buf->dec_pcm;
                                size_t play_samples = dec_samples;
                                if (src_rate != kSampleRate) {
                                    play_samples = xiaozhi_resample_mono(buf->dec_pcm, dec_samples, src_rate,
                                                                         buf->resamp_pcm, kOpusFrameSamples, kSampleRate);
                                    play_mono = buf->resamp_pcm;
                                }
                                if (play_samples > 0) {
                                    feed_pcm_blocking(play_mono, play_samples, buf->play_stereo);
                                    turn_assistant_audio_received = true;
                                    empty_reply_continuation_pending = false;
                                }
                            }
                        }
                    }
                }
            }
        } else if (poll_res < 0) {
            if (exit_after_reply_requested) {
                peer_disconnected = true;
            } else {
                break;
            }
        } else if (peer_disconnected) {
            vTaskDelay(pdMS_TO_TICKS(10));
        }
    }

    // A successfully applied timer still opens if the server disconnects before replying.
    int final_navigation_command = s_pomodoro_navigation_command.exchange(0);
    if (final_navigation_command > 0) pomodoro_navigation.request(os_millis());
    else if (final_navigation_command < 0) pomodoro_navigation.cancel();
    int final_music_cmd = s_music_handoff_command.exchange(0);
    if (final_music_cmd > 0) music_handoff.request(os_millis());
    else if (final_music_cmd < 0) music_handoff.cancel();
    auto navigation_allowed = [&]() {
        return pomodoro_navigation.pending() && s_page_active.load() && !s_stop_requested.load() &&
               !s_exit_app_requested.load() && !s_interrupt_requested.load() &&
               s_pomodoro_navigation_command.load() >= 0;
    };
    auto music_drain_allowed = [&]() {
        return music_handoff.pending() && !s_stop_requested.load() &&
               !s_interrupt_requested.load() && s_music_handoff_command.load() >= 0;
    };
    // Network failure may leave received confirmation audio queued. Drain it before leaving.
    // Bound the wait if the audio device itself stops making progress.
    uint32_t drain_started_ms = os_millis();
    while ((navigation_allowed() || music_drain_allowed()) && !tts_settled(os_millis()) &&
           uint32_t(os_millis() - drain_started_ms) < 6000u) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    if (navigation_allowed()) s_pomodoro_navigation_ready.store(true);
    audio_player_flush_pcm();
    if (use_processed_voice) xiaozhi_voice_stop();
    else audio_player_mic_stop();
    esp_opus_enc_close(enc);
    esp_opus_dec_close(dec);
    esp_transport_close(ws);
    esp_transport_destroy(ws);
    esp_transport_destroy(parent);

    if (s_page_active.load()) {
        set_snapshot(XiaozhiState::Ready, "对话已结束", "按确认键开始新对话");
    }
}

void xiaozhi_task(void *) {
    bool resume_standby = true;
    // Release WakeWord AFE before opening TLS/Opus/VC-AEC so only one AFE exists at a time.
    if (xiaozhi_voice_wake_active()) {
        xiaozhi_voice_stop();
    }
    acquire_perf_locks();
    auto *buf = static_cast<SessionBuffers *>(
        heap_caps_calloc(1, sizeof(SessionBuffers), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (!buf) {
        set_snapshot(XiaozhiState::Error, "PSRAM 不足", "无法启动小智会话");
    } else if (!wifi_manager_is_connected()) {
        set_snapshot(XiaozhiState::WaitingForWifi, "等待 Wi-Fi", "请先在系统设置中连接 Wi-Fi");
    } else {
        bool has_ws = false;
        {
            Lock lk;
            has_ws = s_cfg.has_ws;
        }
        bool force_activation = s_activation_refresh_requested.exchange(false, std::memory_order_acq_rel);
        bool ready = has_ws && !force_activation;
        if (!ready) {
            XiaozhiState cur_st;
            {
                Lock lk;
                cur_st = s_view.state;
            }
            // Keep showing the 6-digit binding code cleanly during background re-polls.
            if (cur_st != XiaozhiState::Binding) {
                set_snapshot(XiaozhiState::Activating, "正在激活小智", "正在获取绑定信息");
            }
            ready = perform_activation(buf);
            // Keep a manually requested error/binding code visible instead of
            // overwriting it with "waiting for wake word" from cached credentials.
            if (force_activation && !ready) resume_standby = false;
        }
        if (ready && !s_stop_requested.load() && s_page_active.load() &&
            s_conversation_requested.exchange(false)) {
            run_conversation(buf);
        }
    }
    if (buf) heap_caps_free(buf);
    release_perf_locks();
    s_task_finished.store(true, std::memory_order_release);
    if (resume_standby && s_page_active.load() && !s_exit_app_requested.load(std::memory_order_acquire) &&
        !s_pomodoro_navigation_ready.load()) {
        s_wake_standby_pending.store(true, std::memory_order_release);
    }
    // The main task deletes this suspended task before reusing its static storage.
    vTaskSuspend(nullptr);
}

void reap_finished_task() {
    if (s_task_handle && s_task_finished.load(std::memory_order_acquire) &&
        eTaskGetState(s_task_handle) == eSuspended) {
        vTaskDelete(s_task_handle);
        s_task_handle = nullptr;
        s_task_finished.store(false, std::memory_order_release);
        s_task_running.store(false, std::memory_order_release);
        if (s_music_playback_cancelled.exchange(false)) music_cancel_pending_playback();
    }
}

void start_task_if_idle(bool start_conversation) {
    reap_finished_task();
    if (s_notification_active.load()) return;
    if (start_conversation) s_conversation_requested.store(true);
    if (s_task_running.exchange(true)) {
        if (start_conversation) music_suspend_for_xiaozhi();
        return;
    }
    radio_snapshot_t radio_snapshot;
    bool radio_ready=radio_service_get_snapshot(&radio_snapshot);
    if (radio_ready && !s_radio_voice_focus)
        s_radio_voice_focus=radio_service_focus_acquire(AUDIO_FOCUS_VOICE,1000);
    if (radio_ready && !s_radio_voice_focus) { s_task_running.store(false); set_snapshot(XiaozhiState::Error,"音频忙","请稍后重试"); return; }
    if (start_conversation) music_suspend_for_xiaozhi();
    s_music_handoff_command.store(0);
    s_music_playback_cancelled.store(false);
    s_stop_requested.store(false);
    s_interrupt_requested.store(false);
    if (!s_task_stack) {
        s_task_stack = static_cast<StackType_t *>(
            heap_caps_calloc(1, kTaskStackBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    }
    if (!s_task_tcb) {
        s_task_tcb = static_cast<StaticTask_t *>(
            heap_caps_calloc(1, sizeof(StaticTask_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    }
    if (!s_task_stack || !s_task_tcb) {
        radio_service_focus_release(AUDIO_FOCUS_VOICE,s_radio_voice_focus); s_radio_voice_focus=0;
        s_task_running.store(false);
        set_snapshot(XiaozhiState::Error, "内存不足", "无法创建小智任务");
        return;
    }
    s_task_handle = xTaskCreateStaticPinnedToCore(
        xiaozhi_task, "xiaozhi", kTaskStackBytes, nullptr, 4, s_task_stack, s_task_tcb, 0);
    if (!s_task_handle) {
        radio_service_focus_release(AUDIO_FOCUS_VOICE,s_radio_voice_focus); s_radio_voice_focus=0;
        s_task_running.store(false);
        set_snapshot(XiaozhiState::Error, "任务启动失败", "按确认键重试");
    }
}

} // namespace

void xiaozhi_service_init(const XiaozhiMcpHost &mcp_host) {
    if (!s_mutex) s_mutex = xSemaphoreCreateMutex();
    uint32_t fsz = 0;
    if (esp_flash_get_size(nullptr, &fsz) == ESP_OK && fsz > 0) {
        s_cached_flash_size = fsz;
    }
    Lock lk;
    s_mcp_host = mcp_host;
    if (s_cfg.loaded) return;
    s_cfg.loaded = true;

    nvs_handle_t h{};
    if (svc_nvs_open(kNvsNs, NVS_READONLY, &h) == ESP_OK) {
        size_t len = sizeof(s_cfg.client_id);
        (void)svc_nvs_get_str(h, "client_id", s_cfg.client_id, &len);
        len = sizeof(s_cfg.ws_url);
        (void)svc_nvs_get_str(h, "ws_url", s_cfg.ws_url, &len);
        len = sizeof(s_cfg.ws_token);
        (void)svc_nvs_get_str(h, "ws_token", s_cfg.ws_token, &len);
        int32_t ver = 1;
        if (svc_nvs_get_i32(h, "ws_ver", &ver) == ESP_OK && ver >= 1 && ver <= 3) {
            s_cfg.ws_version = static_cast<int>(ver);
        }
        svc_nvs_close(h);
    }
    if (!s_cfg.client_id[0]) {
        generate_uuid_v4(s_cfg.client_id, sizeof(s_cfg.client_id));
        s_cfg.dirty_save = true;
    }
    s_cfg.has_ws = s_cfg.ws_url[0] != '\0';
}

void xiaozhi_service_flush_nvs() {
    bool do_clear = false, do_save = false;
    ConfigState snap{};
    {
        Lock lk;
        if (s_cfg.dirty_clear) {
            do_clear = true;
            s_cfg.dirty_clear = false;
        }
        if (s_cfg.dirty_save) {
            do_save = true;
            s_cfg.dirty_save = false;
            snap = s_cfg;
        }
    }
    if (!do_clear && !do_save) return;
    nvs_handle_t h{};
    if (svc_nvs_open(kNvsNs, NVS_READWRITE, &h) != ESP_OK) return;
    if (do_clear) {
        (void)nvs_erase_key(h, "ws_url");
        (void)nvs_erase_key(h, "ws_token");
        (void)nvs_erase_key(h, "ws_ver");
    }
    if (do_save) {
        if (snap.client_id[0]) (void)svc_nvs_set_str(h, "client_id", snap.client_id);
        if (snap.ws_url[0]) (void)svc_nvs_set_str(h, "ws_url", snap.ws_url);
        if (snap.ws_token[0]) (void)svc_nvs_set_str(h, "ws_token", snap.ws_token);
        (void)svc_nvs_set_i32(h, "ws_ver", snap.ws_version);
    }
    (void)svc_nvs_commit(h);
    svc_nvs_close(h);
}

void xiaozhi_service_set_page_active(bool active) {
    s_menu_paused = false;
    bool prev = s_page_active.exchange(active);
    if (active == prev) return;
    if (!active) {
        s_resume_audio_pending = true;
        s_activation_refresh_requested.store(false);
        s_listen_shortcut_pending = false;
        s_pomodoro_navigation_command.store(0);
        s_pomodoro_navigation_ready.store(false);
        s_music_handoff_command.store(0);
        s_music_playback_cancelled.store(true);
        music_cancel_pending_playback();
        s_stop_requested.store(true);
        s_conversation_requested.store(false);
        s_exit_app_requested.store(false);
        if (!s_task_running.load()) {
            xiaozhi_voice_stop();
        }
        s_wake_triggered.store(false); // Discard any callback racing with standby shutdown.
        return;
    }
    s_exit_app_requested.store(false);
    if (!audio_player_mic_available()) {
        set_snapshot(XiaozhiState::NoMic, "无麦克风硬件", "当前板型不支持语音对话");
        return;
    }
    if (!wifi_manager_is_connected()) {
        set_snapshot(XiaozhiState::WaitingForWifi, "等待 Wi-Fi", "正在连接 Wi-Fi，连接后自动激活");
        return;
    }
    bool has_ws = false;
    {
        Lock lk;
        has_ws = s_cfg.has_ws;
    }
    if (has_ws) {
        ensure_wake_word_standby();
    } else {
        s_next_activation_ms.store(0, std::memory_order_release);
        set_snapshot(XiaozhiState::Activating, "正在激活小智", "正在获取设备绑定 ID");
        start_task_if_idle(false);
    }
}

void xiaozhi_service_on_confirm() {
    s_listen_shortcut_pending = false;
    s_pomodoro_navigation_command.store(-1);
    s_pomodoro_navigation_ready.store(false);
    s_music_handoff_command.store(-1);
    s_music_playback_cancelled.store(true);
    music_cancel_pending_playback();
    if (s_notification_active.load()) return;
    if (!s_page_active.load()) return;
    if (!audio_player_mic_available()) {
        set_snapshot(XiaozhiState::NoMic, "无麦克风硬件", "当前板型不支持语音对话");
        return;
    }
    if (!wifi_manager_is_connected()) {
        set_snapshot(XiaozhiState::WaitingForWifi, "等待 Wi-Fi", "请先在系统设置中连接 Wi-Fi");
        return;
    }
    XiaozhiState st;
    {
        Lock lk;
        st = s_view.state;
    }
    if (s_task_running.load()) {
        if (st == XiaozhiState::Speaking) {
            s_interrupt_requested.store(true);
        } else {
            s_stop_requested.store(true);
        }
        return;
    }
    start_task_if_idle(true);
}

void xiaozhi_service_request_listen() {
    if (!s_page_active.load()) return;
    s_listen_shortcut_pending = true;
    if (s_notification_active.load()) return;
    if (!audio_player_mic_available()) {
        s_listen_shortcut_pending = false;
        set_snapshot(XiaozhiState::NoMic, "无麦克风硬件", "当前板型不支持语音对话");
        return;
    }
    if (!wifi_manager_is_connected()) {
        set_snapshot(XiaozhiState::WaitingForWifi, "等待 Wi-Fi", "连接后开始聆听");
        return;
    }
    if (s_task_running.load() && s_stop_requested.load()) return; // Wait for teardown.
    s_listen_shortcut_pending = false;
    XiaozhiState st;
    {
        Lock lk;
        st = s_view.state;
    }
    if (s_task_running.load() && (st == XiaozhiState::Listening || st == XiaozhiState::Connecting)) return;
    if (s_task_running.load() && st != XiaozhiState::Speaking &&
        st != XiaozhiState::Activating && st != XiaozhiState::Binding) {
        s_listen_shortcut_pending = true; // Ready/Error may still be finishing the previous worker.
        return;
    }
    // A new listen request wins over a tool's pending music/page handoff after TTS.
    s_pomodoro_navigation_command.store(-1);
    s_pomodoro_navigation_ready.store(false);
    s_music_handoff_command.store(-1);
    s_music_playback_cancelled.store(true);
    music_cancel_pending_playback();
    if (s_task_running.load()) {
        if (st == XiaozhiState::Speaking) s_interrupt_requested.store(true);
        if (st != XiaozhiState::Activating && st != XiaozhiState::Binding) return;
    }
    start_task_if_idle(true); // Also queues conversation after activation/binding.
}

void xiaozhi_service_get_device_info(XiaozhiDeviceInfo &out) {
    out = {};
    format_device_mac(out.device_id, sizeof(out.device_id));
    out.online = wifi_manager_is_connected();
    Lock lk;
    out.has_credentials = s_cfg.has_ws;
    std::snprintf(out.status, sizeof(out.status), "%s", s_view.status);
    std::snprintf(out.binding_code, sizeof(out.binding_code), "%s", s_view.binding_code);
}

XiaozhiManagementResult xiaozhi_service_refresh_activation() {
    using Result = XiaozhiManagementResult;
    if (!s_page_active.load()) return Result::Unavailable;
    reap_finished_task();
    if (s_task_running.load() || s_notification_active.load()) return Result::Busy;
    if (!wifi_manager_is_connected()) return Result::Offline;
    if (!xiaozhi_voice_stop()) return Result::Busy;
    s_wake_triggered.store(false);
    s_wake_standby_pending.store(false);
    s_activation_refresh_requested.store(true);
    start_task_if_idle(false);
    if (!s_task_running.load()) {
        s_activation_refresh_requested.store(false);
        return Result::Unavailable;
    }
    return Result::Success;
}

XiaozhiManagementResult xiaozhi_service_clear_binding() {
    using Result = XiaozhiManagementResult;
    if (!s_page_active.load()) return Result::Unavailable;
    reap_finished_task();
    if (s_task_running.load() || s_notification_active.load() || !xiaozhi_voice_stop()) return Result::Busy;
    s_wake_triggered.store(false);
    s_wake_standby_pending.store(false);
    nvs_handle_t h{};
    if (svc_nvs_open(kNvsNs, NVS_READWRITE, &h) != ESP_OK) {
        s_wake_standby_pending.store(true);
        return Result::StorageError;
    }
    esp_err_t err = ESP_OK;
    for (const char *key : {"ws_url", "ws_token", "ws_ver"}) {
        esp_err_t erased = nvs_erase_key(h, key);
        if (erased != ESP_OK && erased != ESP_ERR_NVS_NOT_FOUND) { err = erased; break; }
    }
    if (err == ESP_OK) err = svc_nvs_commit(h);
    svc_nvs_close(h);
    if (err != ESP_OK) {
        s_wake_standby_pending.store(true);
        return Result::StorageError;
    }
    {
        Lock lk;
        s_cfg.ws_url[0] = '\0';
        s_cfg.ws_token[0] = '\0';
        s_cfg.ws_version = 1;
        s_cfg.has_ws = false;
        s_cfg.dirty_save = false; // Never restore an old queued credential snapshot after clearing.
        s_cfg.dirty_clear = false;
    }
    set_snapshot(XiaozhiState::Ready, "本地凭据已清除", "KEY 重新激活，云端绑定未解除");
    return Result::Success;
}

bool xiaozhi_service_notification(bool active) {
    radio_snapshot_t radio_snapshot;
    if (active && !s_radio_notification_focus && radio_service_get_snapshot(&radio_snapshot)) {
        s_radio_notification_focus=radio_service_focus_acquire(AUDIO_FOCUS_ALARM,1000);
        if (!s_radio_notification_focus) return false;
    }
    bool was_active = s_notification_active.exchange(active);
    if (!active) {
        if (s_radio_notification_focus) { radio_service_focus_release(AUDIO_FOCUS_ALARM,s_radio_notification_focus); s_radio_notification_focus=0; }
        if (was_active && s_page_active.load()) s_wake_standby_pending.store(true);
        return true;
    }
    s_stop_requested.store(true);
    s_conversation_requested.store(false);
    reap_finished_task();
    if (s_task_running.load()) return false;
    return xiaozhi_voice_stop();
}

void xiaozhi_service_reclaim_idle() {
    reap_finished_task();
    if (s_listen_shortcut_pending && s_page_active.load() && !s_menu_paused && !s_notification_active.load() &&
        wifi_manager_is_connected()) xiaozhi_service_request_listen();
    // Resolve a user cancellation that raced with the worker publishing navigation readiness.
    if (!s_task_running.load() && s_pomodoro_navigation_command.load() < 0) {
        s_pomodoro_navigation_ready.store(false);
        s_pomodoro_navigation_command.store(0);
        if (s_page_active.load()) s_wake_standby_pending.store(true);
    }
    bool inactive_stopped = false;
    if (!s_page_active.load() && !s_task_running.load()) inactive_stopped = xiaozhi_voice_stop();
    if (inactive_stopped && s_resume_audio_pending) {
        if (s_radio_voice_focus) {
            radio_service_focus_release(AUDIO_FOCUS_VOICE, s_radio_voice_focus);
            s_radio_voice_focus = 0;
        }
        music_resume_after_xiaozhi();
        s_resume_audio_pending = false;
    }
    if (s_menu_paused) return; // Menus must not restart capture or activation workers.
    if (s_pomodoro_navigation_ready.load()) return;
    if (s_notification_active.load()) return;
    if (s_page_active.load(std::memory_order_acquire) &&
        !s_task_running.load(std::memory_order_acquire)) {
        if (s_wake_triggered.exchange(false, std::memory_order_acq_rel)) {
            xiaozhi_voice_stop();
            start_task_if_idle(true);
            return;
        }
        if (s_wake_standby_pending.exchange(false, std::memory_order_acq_rel)) {
            ensure_wake_word_standby();
        }
        static bool s_was_music_playing = false;
        static char s_last_music_title[96]{};
        bool cur_music_playing = music_is_active_playback() || radio_app_active();
        char cur_title[96]{};
        if (cur_music_playing) (void)music_get_current_title(cur_title, sizeof(cur_title));
        if (cur_music_playing != s_was_music_playing ||
            (cur_music_playing && std::strcmp(cur_title, s_last_music_title) != 0)) {
            s_was_music_playing = cur_music_playing;
            std::snprintf(s_last_music_title, sizeof(s_last_music_title), "%s", cur_title);
            ensure_wake_word_standby();
        }
        if (audio_player_mic_available()) {
            bool wifi_ok = wifi_manager_is_connected();
            XiaozhiState cur_st;
            bool has_ws = false;
            {
                Lock lk;
                cur_st = s_view.state;
                has_ws = s_cfg.has_ws;
            }
            if (!wifi_ok) {
                if (cur_st != XiaozhiState::WaitingForWifi) {
                    set_snapshot(XiaozhiState::WaitingForWifi, "等待 Wi-Fi", "正在连接 Wi-Fi，连接后自动激活");
                }
            } else if (!has_ws) {
                uint32_t next_ms = s_next_activation_ms.load(std::memory_order_acquire);
                uint32_t now_ms = os_millis();
                if (cur_st == XiaozhiState::WaitingForWifi || cur_st == XiaozhiState::Inactive ||
                    ((cur_st == XiaozhiState::Binding || cur_st == XiaozhiState::Error) &&
                     (next_ms == 0 || int32_t(now_ms - next_ms) >= 0))) {
                    start_task_if_idle(false);
                }
            } else if (cur_st == XiaozhiState::WaitingForWifi || cur_st == XiaozhiState::Inactive) {
                ensure_wake_word_standby();
            }
        }
    }
    if (!s_page_active.load(std::memory_order_acquire) &&
        !s_task_running.load(std::memory_order_acquire) &&
        s_task_handle == nullptr) {
        if (s_task_stack) {
            heap_caps_free(s_task_stack);
            s_task_stack = nullptr;
        }
        if (s_task_tcb) {
            heap_caps_free(s_task_tcb);
            s_task_tcb = nullptr;
        }
    }
}

bool xiaozhi_service_get_snapshot(uint32_t &version, XiaozhiView &out) {
    Lock lk;
    if (version == s_view_version) return false;
    version = s_view_version;
    out = s_view;
    return true;
}

bool xiaozhi_service_quiescent() {
    return !s_task_running.load() && !s_wake_triggered.load() &&
           !xiaozhi_voice_wake_active() && !audio_player_mic_active() && !s_radio_voice_focus;
}

void xiaozhi_service_pause_menu(bool paused) {
    if (s_menu_paused == paused) return;
    s_menu_paused = paused;
    if (paused) {
        s_listen_shortcut_pending = false;
        s_stop_requested.store(true);
        s_conversation_requested.store(false);
        s_wake_triggered.store(false);
        if (!s_task_running.load()) xiaozhi_voice_stop();
    } else if (s_page_active.load()) {
        s_wake_standby_pending.store(true);
    }
}

void xiaozhi_service_interrupt_to_listen() {
    if (!s_page_active.load() || s_menu_paused) return;
    s_pomodoro_navigation_command.store(-1);
    s_pomodoro_navigation_ready.store(false);
    s_music_handoff_command.store(-1);
    s_music_playback_cancelled.store(true);
    music_cancel_pending_playback();
    s_wake_triggered.store(false);
    s_exit_app_requested.store(false);
    if (s_task_running.load() && !s_stop_requested.load()) {
        // Preserve TLS/Opus/capture ownership; the worker restarts listen:start.
        s_listen_shortcut_pending = false;
        s_interrupt_requested.store(true);
    } else {
        xiaozhi_service_request_listen(); // Queue only if a previous task is closing.
    }
}

bool xiaozhi_service_blocks_idle() {
    if (!s_page_active.load()) return false;
    Lock lk;
    return xiaozhi_blocks_idle(s_view.state, s_task_running.load(),
                               s_wake_triggered.load(), s_listen_shortcut_pending.load());
}

bool xiaozhi_service_needs_fast_redraw() {
    Lock lk;
    return s_view.state == XiaozhiState::Activating ||
           s_view.state == XiaozhiState::Binding ||
           s_view.state == XiaozhiState::Connecting ||
           s_view.state == XiaozhiState::Listening ||
           s_view.state == XiaozhiState::Speaking;
}

bool xiaozhi_service_take_exit_request() {
    return s_exit_app_requested.exchange(false, std::memory_order_acq_rel);
}

void xiaozhi_service_schedule_pomodoro(bool open) {
    s_pomodoro_navigation_command.store(open ? 1 : -1);
    if (!open) s_pomodoro_navigation_ready.store(false);
}

bool xiaozhi_service_should_open_pomodoro() {
    return s_page_active.load() && !s_task_running.load() && s_pomodoro_navigation_ready.load();
}

void xiaozhi_service_begin_music_command() {
    // Reset before the blocking main-task handoff so a button cancellation during it wins.
    if (!s_stop_requested.load() && !s_interrupt_requested.load()) {
        s_music_playback_cancelled.store(false);
    }
}

void xiaozhi_service_schedule_music_handoff(bool pending) {
    s_music_handoff_command.store(pending && !s_music_playback_cancelled.load() ? 1 : -1);
}

} // namespace weather_clock
