#pragma once
#include "xiaozhi_core.h"

namespace weather_clock {

// Initializes mutexes and loads cached Xiaozhi binding config from NVS.
// Must be called from an internal-RAM stacked task (main/worker).
void xiaozhi_service_init(const XiaozhiMcpHost &mcp_host);

// Called when entering or leaving the Xiaozhi page (or Weather Clock app).
void xiaozhi_service_set_page_active(bool active);

// Button trigger on the Xiaozhi page:
// - Ready/Error/Binding: activate or start conversation
// - Speaking: interrupt TTS and resume listening
// - Listening/Connecting: stop conversation and return to Ready
void xiaozhi_service_on_confirm();

// Main-task shortcut: start/interrupt into listening; never toggles listening off.
void xiaozhi_service_request_listen();
// Main-task lifecycle used by the fused desktop; no second voice service.
void xiaozhi_service_interrupt_to_listen();
void xiaozhi_service_pause_menu(bool paused);
bool xiaozhi_service_quiescent();

struct XiaozhiDeviceInfo {
    char device_id[24]{};
    char status[40]{};
    char binding_code[24]{};
    bool online = false;
    bool has_credentials = false; // Local cache, not proof of cloud account ownership.
};
enum class XiaozhiManagementResult { Success, Busy, Offline, StorageError, Unavailable };
void xiaozhi_service_get_device_info(XiaozhiDeviceInfo &out);
// Main task only; refuse while a session is running. Refresh preserves cached credentials.
XiaozhiManagementResult xiaozhi_service_refresh_activation();
// Erases only local WebSocket credentials, with a checked NVS commit. Does not unbind cloud account.
XiaozhiManagementResult xiaozhi_service_clear_binding();

// Persists any pending NVS updates (client_id, ws_url, ws_token, ws_version, clear).
// Must be called periodically from an internal-RAM stacked task (e.g. main task).
void xiaozhi_service_flush_nvs();

// Reclaims PSRAM task stack once the session task has exited and handles
// main-task-only WakeNet standby restarts (safe for flash/mmap access).
void xiaozhi_service_reclaim_idle();
// Main-task audio arbitration: true once the voice tasks have released the microphone.
bool xiaozhi_service_notification(bool active);

// Copies the latest UI snapshot into `out`; returns true if changed since `*version`.
bool xiaozhi_service_get_snapshot(uint32_t &version, XiaozhiView &out);

// True while a conversation or activation animation needs faster UI redraw (~250ms).
bool xiaozhi_service_needs_fast_redraw();

// Safe read-only probe: protect pending wake, active session and worker teardown.
bool xiaozhi_service_blocks_idle();

// Consumes a pending voice-triggered request to exit the Xiaozhi app back to launcher.
bool xiaozhi_service_take_exit_request();
// Called after a successful local start/cancel command; no UI calls on the worker.
void xiaozhi_service_schedule_pomodoro(bool open);
// Main task only. Remains true if a modal or a full navigation stack prevents opening.
bool xiaozhi_service_should_open_pomodoro();
// Called before blocking on the music main-task handoff; later user cancellation wins.
void xiaozhi_service_begin_music_command();
// Called after a successful self.music command that should start playback after TTS finishes.
void xiaozhi_service_schedule_music_handoff(bool pending);

} // namespace weather_clock
