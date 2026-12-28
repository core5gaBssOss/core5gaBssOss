#pragma once

#include <spdlog/spdlog.h>

#include <exception>

namespace sbi_core {

// ADR-0954: runs `loop`, the whole work of a background thread, and starts it again when it throws:
// a store that restarts must not end the thread, and an exception that leaves a thread ends the
// process. `pause(seconds)` waits and returns false when the process stops; `loop` returns when it
// is done or the process stops. What `loop` has to keep over an error lives outside of it.
template <typename Pause, typename Loop>
void keep_running(const char* name, const Pause& pause, const Loop& loop) {
    for (;;) {
        try {
            loop();
            return;
        } catch (const std::exception& e) {
            spdlog::warn("{} failed, it goes on in a second: {}", name, e.what());
        }
        if (!pause(1)) {
            return;
        }
    }
}

} // namespace sbi_core
