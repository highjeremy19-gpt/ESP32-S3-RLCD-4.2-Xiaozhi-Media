#pragma once
#include "xiaozhi_core.h"
#include <cstring>

namespace weather_clock {
// Owned by the conversation worker; UI navigation waits for worker teardown too.
class XiaozhiReplyNavigation {
public:
    void request(uint32_t now) { pending_ = true; started_ = false; since_ = now; }
    void cancel() { pending_ = false; started_ = false; }
    void reply_started() { if (pending_) started_ = true; }
    bool pending() const { return pending_; }
    bool ready(uint32_t now, bool finished, bool settled) const {
        return pending_ && ((started_ && finished && settled) ||
                            (!started_ && uint32_t(now - since_) >= 15000u));
    }
private:
    bool pending_ = false, started_ = false;
    uint32_t since_ = 0;
};

// A transport read can contain only part of a frame. A message can span CONT frames.
class XiaozhiWsAssembler {
public:
    XiaozhiWsAssembler(char *data, size_t capacity) : data_(data), capacity_(capacity) {}
    // -1 invalid/oversized; 0 incomplete/control; 1 complete data; 2 close.
    int append(int op, bool fin, size_t frame_size, const char *chunk, size_t n) {
        if (failed_) return -1;
        if (!remaining_) {
            if (delivered_) { used_ = 0; delivered_ = false; }
            frame_op_ = op;
            frame_fin_ = fin;
            remaining_ = frame_size;
            if (op == 0) {
                if (!message_op_) return fail();
            } else if (op == 1 || op == 2) {
                if (message_op_) return fail();
                message_op_ = op;
            } else if (op != 8 && op != 9 && op != 10) return fail();
            if (op >= 8 && (!fin || frame_size > 125)) return fail();
            if (op < 8 && (frame_size >= capacity_ || used_ >= capacity_ - frame_size)) return fail();
        }
        if (n > remaining_) return fail();
        if (frame_op_ < 8 && n) {
            std::memcpy(data_ + used_, chunk, n);
            used_ += n;
        }
        remaining_ -= n;
        if (remaining_) return 0;
        if (frame_op_ == 8) return 2;
        if (frame_op_ >= 8 || !frame_fin_) return 0;
        data_[used_] = '\0';
        delivered_op_ = message_op_;
        message_op_ = 0;
        delivered_ = true;
        return 1;
    }
    size_t size() const { return used_; }
    int opcode() const { return delivered_op_; }
private:
    int fail() { failed_ = true; return -1; }
    char *data_;
    size_t capacity_, used_ = 0, remaining_ = 0;
    int message_op_ = 0, frame_op_ = 0, delivered_op_ = 0;
    bool frame_fin_ = false, delivered_ = false, failed_ = false;
};

inline XiaozhiState xiaozhi_reply_state(bool speaking, bool draining) {
    return speaking || draining ? XiaozhiState::Speaking : XiaozhiState::Listening;
}

inline bool xiaozhi_playback_settled(uint32_t now, uint32_t stop_ms,
                                    uint32_t last_output_ms, bool drained) {
    return drained && (!stop_ms || int32_t(now - stop_ms) >= 700) &&
           (!last_output_ms || int32_t(now - last_output_ms) >= 120);
}
} // namespace weather_clock
