#pragma once
#include "xiaozhi_core.h"
namespace weather_clock {
inline bool xiaozhi_blocks_idle(XiaozhiState state, bool worker_running,
                                bool wake_pending, bool listen_pending) {
    return worker_running || wake_pending || listen_pending ||
           state == XiaozhiState::Activating || state == XiaozhiState::Connecting ||
           state == XiaozhiState::Listening || state == XiaozhiState::Speaking;
}
} // namespace weather_clock
