#include "xiaozhi_voice.h"

extern "C" {
#include "os_app_api.h"
}

#include "esp_afe_config.h"
#include "esp_afe_sr_iface.h"
#include "esp_afe_sr_models.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_pm.h"
#include "model_path.h"

#include "freertos/FreeRTOS.h"
#include "freertos/stream_buffer.h"
#include "freertos/task.h"

#include <atomic>
#include <cstring>

namespace weather_clock {
namespace {

constexpr const char *kTag = "XiaozhiVoice";
constexpr int kSampleRate = 16000;
constexpr int kChannels = 2; // "MM": L=MIC1, R=MIC2 (dual-mic array on Waveshare RLCD-4.2)
constexpr uint32_t kWakeFeedStackBytes = 6144;
constexpr uint32_t kConvFeedStackBytes = 10240;
constexpr uint32_t kDetectStackBytes = 4096;
constexpr size_t kStreamBytes = 16 * 1024;
constexpr UBaseType_t kTaskPrio = 5;

enum class PipelineMode { None, WakeWord, Conversation };

std::atomic<bool> s_running{false};
std::atomic<bool> s_streaming{false};
std::atomic<bool> s_feed_exited{true};
std::atomic<bool> s_detect_exited{true};
std::atomic<PipelineMode> s_mode{PipelineMode::None};
std::atomic<XiaozhiWakeCallback> s_wake_cb{nullptr};

TaskHandle_t s_feed_task = nullptr;
TaskHandle_t s_detect_task = nullptr;
StackType_t *s_feed_stack = nullptr;
StackType_t *s_detect_stack = nullptr;
// apps/linker.lf puts all libapps.a .bss into PSRAM; FreeRTOS TCBs and
// StreamBuffer control structs MUST live in internal DRAM.
StaticTask_t *s_feed_tcb = nullptr;
StaticTask_t *s_detect_tcb = nullptr;

int16_t *s_capture_buf = nullptr;
int s_chunk_samples = 0;

srmodel_list_t *s_models = nullptr;
const esp_afe_sr_iface_t *s_afe_iface = nullptr;
esp_afe_sr_data_t *s_afe_data = nullptr;

StreamBufferHandle_t s_stream = nullptr;
uint8_t *s_stream_storage = nullptr;
StaticStreamBuffer_t *s_stream_ctrl = nullptr;

esp_pm_lock_handle_t s_pm_cpu = nullptr;
esp_pm_lock_handle_t s_pm_sleep = nullptr;
bool s_pm_held = false;

void voice_pm_acquire() {
    if (s_pm_held) return;
    if (!s_pm_cpu) esp_pm_lock_create(ESP_PM_CPU_FREQ_MAX, 0, "xz_vcpu", &s_pm_cpu);
    if (!s_pm_sleep) esp_pm_lock_create(ESP_PM_NO_LIGHT_SLEEP, 0, "xz_vslp", &s_pm_sleep);
    if (s_pm_cpu) esp_pm_lock_acquire(s_pm_cpu);
    if (s_pm_sleep) esp_pm_lock_acquire(s_pm_sleep);
    s_pm_held = true;
}

void voice_pm_release() {
    if (!s_pm_held) return;
    if (s_pm_sleep) esp_pm_lock_release(s_pm_sleep);
    if (s_pm_cpu) esp_pm_lock_release(s_pm_cpu);
    s_pm_held = false;
}

bool ensure_stream() {
    if (s_stream) {
        xStreamBufferReset(s_stream);
        return true;
    }
    s_stream_storage = static_cast<uint8_t *>(
        heap_caps_calloc(1, kStreamBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    s_stream_ctrl = static_cast<StaticStreamBuffer_t *>(
        heap_caps_calloc(1, sizeof(StaticStreamBuffer_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    if (!s_stream_storage || !s_stream_ctrl) {
        heap_caps_free(s_stream_storage); s_stream_storage = nullptr;
        heap_caps_free(s_stream_ctrl); s_stream_ctrl = nullptr;
        return false;
    }
    s_stream = xStreamBufferCreateStatic(kStreamBytes, 1, s_stream_storage, s_stream_ctrl);
    if (!s_stream) {
        heap_caps_free(s_stream_storage); s_stream_storage = nullptr;
        heap_caps_free(s_stream_ctrl); s_stream_ctrl = nullptr;
        return false;
    }
    return true;
}

void release_afe() {
    if (s_afe_data && s_afe_iface) {
        s_afe_iface->destroy(s_afe_data);
    }
    s_afe_data = nullptr;
    s_afe_iface = nullptr;
    // Keep s_models (read-only flash mmap) cached so stopping/restarting AFE from
    // PSRAM-stacked tasks never invokes esp_partition_munmap() (which disables cache).
    s_mode.store(PipelineMode::None, std::memory_order_release);
}

void release_buffers() {
    if (s_capture_buf) {
        heap_caps_free(s_capture_buf);
        s_capture_buf = nullptr;
    }
    s_chunk_samples = 0;
    if (s_feed_stack) {
        heap_caps_free(s_feed_stack);
        s_feed_stack = nullptr;
    }
    if (s_detect_stack) {
        heap_caps_free(s_detect_stack);
        s_detect_stack = nullptr;
    }
    if (s_feed_tcb) {
        heap_caps_free(s_feed_tcb);
        s_feed_tcb = nullptr;
    }
    if (s_detect_tcb) {
        heap_caps_free(s_detect_tcb);
        s_detect_tcb = nullptr;
    }
}

void feed_task(void *) {
    int16_t *stereo = s_capture_buf;
    int chunk = s_chunk_samples;
    uint32_t next_lvl_ms = os_millis() + 3000;
    while (s_running.load(std::memory_order_acquire) && stereo && chunk > 0) {
        int got_total = 0;
        while (got_total < chunk && s_running.load(std::memory_order_acquire)) {
            int got = audio_player_mic_read(stereo + got_total * kChannels, chunk - got_total, 40);
            if (got > 0) {
                got_total += got;
            } else {
                vTaskDelay(pdMS_TO_TICKS(5));
            }
        }
        if (got_total >= chunk && s_afe_iface && s_afe_data && s_running.load(std::memory_order_acquire)) {
            uint32_t now_ms = os_millis();
            if (int32_t(now_ms - next_lvl_ms) >= 0) {
                int peak_l = 0, peak_r = 0;
                for (int i = 0; i < chunk; ++i) {
                    int l = stereo[i * kChannels];
                    int r = stereo[i * kChannels + 1];
                    if (l < 0) l = -l;
                    if (r < 0) r = -r;
                    if (l > peak_l) peak_l = l;
                    if (r > peak_r) peak_r = r;
                }
                ESP_LOGI(kTag, "mic level: L=%d R=%d stream=%d",
                         peak_l, peak_r, s_streaming.load(std::memory_order_relaxed) ? 1 : 0);
                next_lvl_ms = now_ms + 3000;
            }
            if (s_afe_iface->feed(s_afe_data, stereo) < 0) {
                ESP_LOGW(kTag, "AFE feed error");
                break;
            }
        }
    }
    s_feed_exited.store(true, std::memory_order_release);
    vTaskSuspend(nullptr);
}

void detect_task(void *) {
    while (s_running.load(std::memory_order_acquire) && s_afe_iface && s_afe_data) {
        afe_fetch_result_t *res = s_afe_iface->fetch_with_delay(s_afe_data, pdMS_TO_TICKS(100));
        if (!res || res->ret_value == ESP_FAIL) continue;

        PipelineMode mode = s_mode.load(std::memory_order_acquire);
        if (mode == PipelineMode::WakeWord) {
            if (res->wakeup_state == WAKENET_DETECTED) {
                ESP_LOGI(kTag, "WakeNet detected!");
                XiaozhiWakeCallback cb = s_wake_cb.load(std::memory_order_acquire);
                if (cb) cb();
            }
        } else if (mode == PipelineMode::Conversation) {
            if (s_streaming.load(std::memory_order_acquire) && s_stream && res->data && res->data_size > 0) {
                if (xStreamBufferSpacesAvailable(s_stream) >= static_cast<size_t>(res->data_size)) {
                    (void)xStreamBufferSend(s_stream, res->data, static_cast<size_t>(res->data_size), 0);
                }
            }
        }
    }
    s_detect_exited.store(true, std::memory_order_release);
    vTaskSuspend(nullptr);
}

bool start_pipeline(PipelineMode target) {
    if (!xiaozhi_voice_stop()) return false;

    if (!audio_player_mic_available()) return false;
    if (target == PipelineMode::Conversation && !ensure_stream()) return false;

    if (audio_player_mic_start(kSampleRate) != 0) {
        ESP_LOGW(kTag, "mic start failed");
        return false;
    }

    afe_config_t *cfg = nullptr;
    if (target == PipelineMode::WakeWord) {
        if (!s_models) {
            s_models = esp_srmodel_init("model");
        }
        if (!s_models || s_models->num <= 0) {
            ESP_LOGW(kTag, "model partition unavailable; falling back to button trigger");
            release_afe();
            audio_player_mic_stop();
            return false;
        }
        // Standard I2S on ES7210 delivers L=MIC1, R=MIC2 (dual-mic array, no speaker ref).
        // Using "MM" with aec_init=false enables 2-mic WakeNet without cancelling user speech.
        cfg = afe_config_init("MM", s_models, AFE_TYPE_SR, AFE_MODE_HIGH_PERF);
        if (cfg) {
            cfg->aec_init = false;
            cfg->memory_alloc_mode = AFE_MEMORY_ALLOC_MORE_PSRAM;
            cfg->afe_perferred_core = 1;
            cfg->afe_perferred_priority = kTaskPrio;
        }
    } else {
        cfg = afe_config_init("MM", nullptr, AFE_TYPE_VC, AFE_MODE_HIGH_PERF);
        if (cfg) {
            cfg->aec_init = false;
            cfg->wakenet_init = false;
            cfg->vad_init = false;
            cfg->agc_init = false;
            cfg->memory_alloc_mode = AFE_MEMORY_ALLOC_MORE_PSRAM;
            cfg->afe_perferred_core = 1;
            cfg->afe_perferred_priority = kTaskPrio;
        }
    }

    if (!cfg) {
        release_afe();
        audio_player_mic_stop();
        return false;
    }
    cfg = afe_config_check(cfg);
    s_afe_iface = cfg ? esp_afe_handle_from_config(cfg) : nullptr;
    s_afe_data = s_afe_iface ? s_afe_iface->create_from_config(cfg) : nullptr;
    afe_config_free(cfg);

    if (!s_afe_iface || !s_afe_data) {
        ESP_LOGW(kTag, "AFE create failed (mode=%d)", static_cast<int>(target));
        release_afe();
        audio_player_mic_stop();
        return false;
    }

    s_chunk_samples = s_afe_iface->get_feed_chunksize(s_afe_data);
    int ch = s_afe_iface->get_feed_channel_num(s_afe_data);
    if (s_chunk_samples <= 0 || ch != kChannels) {
        ESP_LOGW(kTag, "unexpected AFE format: chunk=%d ch=%d", s_chunk_samples, ch);
        release_afe();
        audio_player_mic_stop();
        return false;
    }

    size_t cap_bytes = static_cast<size_t>(s_chunk_samples) * kChannels * sizeof(int16_t);
    s_capture_buf = static_cast<int16_t *>(heap_caps_calloc(1, cap_bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    uint32_t feed_stack_bytes = (target == PipelineMode::Conversation) ? kConvFeedStackBytes : kWakeFeedStackBytes;
    s_feed_stack = static_cast<StackType_t *>(heap_caps_calloc(1, feed_stack_bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    s_detect_stack = static_cast<StackType_t *>(heap_caps_calloc(1, kDetectStackBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    s_feed_tcb = static_cast<StaticTask_t *>(heap_caps_calloc(1, sizeof(StaticTask_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    s_detect_tcb = static_cast<StaticTask_t *>(heap_caps_calloc(1, sizeof(StaticTask_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));

    if (!s_capture_buf || !s_feed_stack || !s_detect_stack || !s_feed_tcb || !s_detect_tcb) {
        ESP_LOGW(kTag, "alloc failed for voice tasks");
        release_buffers();
        release_afe();
        audio_player_mic_stop();
        return false;
    }

    s_mode.store(target, std::memory_order_release);
    s_streaming.store(target == PipelineMode::Conversation, std::memory_order_release);
    s_running.store(true, std::memory_order_release);
    s_feed_exited.store(false, std::memory_order_release);
    s_detect_exited.store(false, std::memory_order_release);
    voice_pm_acquire();

    s_feed_task = xTaskCreateStaticPinnedToCore(
        feed_task, "xz_feed", feed_stack_bytes, nullptr, kTaskPrio, s_feed_stack, s_feed_tcb, 0);
    s_detect_task = xTaskCreateStaticPinnedToCore(
        detect_task, "xz_det", kDetectStackBytes, nullptr, kTaskPrio, s_detect_stack, s_detect_tcb, 1);

    if (!s_feed_task || !s_detect_task) {
        xiaozhi_voice_stop();
        return false;
    }
    ESP_LOGI(kTag, "voice pipeline started (mode=%d chunk=%d)", static_cast<int>(target), s_chunk_samples);
    return true;
}

} // namespace

bool xiaozhi_voice_start_wake_word(XiaozhiWakeCallback on_wake) {
    s_wake_cb.store(on_wake, std::memory_order_release);
    return start_pipeline(PipelineMode::WakeWord);
}

bool xiaozhi_voice_start_conversation() {
    return start_pipeline(PipelineMode::Conversation);
}

bool xiaozhi_voice_stop() {
    s_running.store(false, std::memory_order_release);
    s_streaming.store(false, std::memory_order_release);
    auto suspended = [](TaskHandle_t task) {
        return !task || eTaskGetState(task) == eSuspended;
    };
    for (int i = 0; i < 60 && (!suspended(s_feed_task) || !suspended(s_detect_task)); ++i) {
        vTaskDelay(pdMS_TO_TICKS(15));
    }
    if (!suspended(s_feed_task) || !suspended(s_detect_task)) {
        ESP_LOGW(kTag, "voice teardown deferred: worker still active");
        return false; // Never free memory or AFE still accessed by a worker.
    }
    if (s_feed_task) {
        vTaskDelete(s_feed_task);
        s_feed_task = nullptr;
    }
    if (s_detect_task) {
        vTaskDelete(s_detect_task);
        s_detect_task = nullptr;
    }
    s_feed_exited.store(true, std::memory_order_release);
    s_detect_exited.store(true, std::memory_order_release);
    release_buffers();
    release_afe();
    if (audio_player_mic_active()) {
        audio_player_mic_stop();
    }
    if (s_stream) {
        vStreamBufferDelete(s_stream);
        s_stream = nullptr;
    }
    if (s_stream_storage) {
        heap_caps_free(s_stream_storage);
        s_stream_storage = nullptr;
    }
    if (s_stream_ctrl) {
        heap_caps_free(s_stream_ctrl);
        s_stream_ctrl = nullptr;
    }
    voice_pm_release();
    return true;
}

void xiaozhi_voice_set_streaming(bool enabled) {
    s_streaming.store(false, std::memory_order_release);
    if (s_stream) {
        xStreamBufferReset(s_stream);
    }
    if (s_afe_iface && s_afe_data && s_afe_iface->reset_buffer) {
        s_afe_iface->reset_buffer(s_afe_data);
    }
    if (enabled && s_running.load(std::memory_order_acquire) &&
        s_mode.load(std::memory_order_acquire) == PipelineMode::Conversation) {
        s_streaming.store(true, std::memory_order_release);
    }
}

bool xiaozhi_voice_read_processed(int16_t *mono_out, size_t sample_count, uint32_t timeout_ms) {
    if (!mono_out || sample_count == 0 || !s_stream) return false;
    size_t want_bytes = sample_count * sizeof(int16_t);
    uint32_t deadline = os_millis() + timeout_ms;
    while (s_running.load(std::memory_order_acquire)) {
        if (xStreamBufferBytesAvailable(s_stream) >= want_bytes) {
            size_t got = 0;
            while (got < want_bytes && s_running.load(std::memory_order_acquire)) {
                size_t n = xStreamBufferReceive(
                    s_stream,
                    reinterpret_cast<uint8_t *>(mono_out) + got,
                    want_bytes - got,
                    pdMS_TO_TICKS(10));
                if (n == 0) break;
                got += n;
            }
            return got == want_bytes;
        }
        if (timeout_ms == 0 || int32_t(deadline - os_millis()) <= 0) {
            return false;
        }
        vTaskDelay(pdMS_TO_TICKS(5));
    }
    return false;
}

bool xiaozhi_voice_wake_active() {
    return s_running.load(std::memory_order_acquire) &&
           s_mode.load(std::memory_order_acquire) == PipelineMode::WakeWord;
}

bool xiaozhi_voice_aec_active() {
    return s_running.load(std::memory_order_acquire) &&
           s_mode.load(std::memory_order_acquire) == PipelineMode::Conversation;
}

} // namespace weather_clock
