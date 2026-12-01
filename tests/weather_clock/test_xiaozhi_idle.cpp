#include "xiaozhi_idle_policy.h"
#include <cassert>
#include <initializer_list>
#include <cstdio>
using namespace weather_clock;
int main() {
    for (auto state : {XiaozhiState::Ready, XiaozhiState::Inactive, XiaozhiState::NoMic,
                       XiaozhiState::WaitingForWifi, XiaozhiState::Binding, XiaozhiState::Error}) {
        assert(!xiaozhi_blocks_idle(state, false, false, false));
        assert(xiaozhi_blocks_idle(state, true, false, false));
        assert(xiaozhi_blocks_idle(state, false, true, false));
        assert(xiaozhi_blocks_idle(state, false, false, true));
    }
    for (auto state : {XiaozhiState::Activating, XiaozhiState::Connecting,
                       XiaozhiState::Listening, XiaozhiState::Speaking})
        assert(xiaozhi_blocks_idle(state, false, false, false));
    // Ready can be published before the worker has finished teardown.
    assert(xiaozhi_blocks_idle(XiaozhiState::Ready, true, false, false));
    assert(!xiaozhi_blocks_idle(XiaozhiState::Ready, false, false, false));
    std::puts("xiaozhi idle policy: PASS");
}
