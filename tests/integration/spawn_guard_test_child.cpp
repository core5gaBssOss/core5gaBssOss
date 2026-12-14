// ADR-0779: the child process test_spawn_guard.cpp spawns through nf_test::SpawnedProcess. With
// SPAWN_GUARD_TEST_IGNORE_SIGTERM=1 in its environment it ignores SIGTERM, standing in for an NF
// whose shutdown hangs; otherwise SIGTERM ends it at once. It prints "ready" once its signal
// disposition is set, so the test knows a SIGTERM sent after that line meets the intended handling.

#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unistd.h>

int main() {
    const char* ignore = std::getenv("SPAWN_GUARD_TEST_IGNORE_SIGTERM");
    if (ignore != nullptr && std::strcmp(ignore, "1") == 0) {
        std::signal(SIGTERM, SIG_IGN);
    }
    std::puts("ready");
    std::fflush(stdout);
    for (;;) {
        pause();
    }
}
