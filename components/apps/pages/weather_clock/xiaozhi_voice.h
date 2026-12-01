#pragma once
#include <cstddef>
#include <cstdint>

namespace weather_clock {

using XiaozhiWakeCallback = void (*)();

// Starts WakeNet9s ("你好小智") + SR ("MM", AEC disabled) listening using the `model` partition.
// Returns false gracefully if the model partition or microphone is unavailable.
bool xiaozhi_voice_start_wake_word(XiaozhiWakeCallback on_wake);

// Stops any active WakeWord pipeline and starts the VOIP ("MM", AEC disabled) conversation pipeline.
// Returns true if the voice pipeline is running and processed mono PCM is available via read_processed().
bool xiaozhi_voice_start_conversation();

// Stops whichever ESP-SR pipeline is running, releases AFE/task buffers (models remain cached), and stops mic capture.
// Returns false while a worker is still exiting; its storage remains allocated.
bool xiaozhi_voice_stop();

// Controls whether conversation output is pushed to the processed PCM stream.
void xiaozhi_voice_set_streaming(bool enabled);

// Reads 16 kHz mono processed PCM samples from the conversation pipeline.
bool xiaozhi_voice_read_processed(int16_t *mono_out, size_t sample_count, uint32_t timeout_ms);

// True if WakeWord listening is currently active.
bool xiaozhi_voice_wake_active();

// True if Conversation pipeline is currently active.
bool xiaozhi_voice_aec_active();

} // namespace weather_clock
