// Alternate normal and request-scoped priority under single-CPU contention.
// All changes apply only to the test process and its own threads.
#include "darwin/request_priority.hpp"
#include <atomic>
#include <thread>
#include <vector>
#include <iostream>

using iuwp::system_process::RequestPriority;
using Clock = std::chrono::steady_clock;

static unsigned work(unsigned x) {
    for (unsigned i = 0; i != 1500000; ++i) x = x * 1664525u + 1013904223u + (x >> 13);
    return x;
}

int main() {
    DWORD_PTR mask, host;
    if (!GetProcessAffinityMask(GetCurrentProcess(), &mask, &host) ||
        !SetProcessAffinityMask(GetCurrentProcess(), mask & -mask)) return 1;
    auto priority = [] { return GetThreadPriority(GetCurrentThread()); };
    auto t = Clock::now();
    {
        RequestPriority scope;
        scope.request(t);
        if (priority() != THREAD_PRIORITY_ABOVE_NORMAL) return 2;
        scope.request(t + std::chrono::milliseconds(12));
        scope.poll(t + std::chrono::milliseconds(17));
        if (priority() != THREAD_PRIORITY_NORMAL) return 3;
        scope.request(t + std::chrono::milliseconds(18));
        if (priority() != THREAD_PRIORITY_NORMAL) return 4;
        scope.request(t + std::chrono::milliseconds(40));
        if (priority() != THREAD_PRIORITY_ABOVE_NORMAL) return 5;
    }
    if (priority() != THREAD_PRIORITY_NORMAL) return 6;
    std::atomic<bool> stop{false};
    std::atomic<unsigned> sink{0};
    std::vector<std::thread> busy;
    for (int i = 0; i < 3; ++i)
        busy.emplace_back([&] {
            unsigned x = 1;
            while (!stop.load()) x = work(x);
            sink.fetch_add(x);
        });
    RequestPriority scope;
    for (unsigned i = 0; i < 100; ++i) {
        bool boost = (i ^ (i >> 1)) & 1;
        Sleep(35);
        auto start = Clock::now();
        if (boost) scope.request(start);
        if (priority() != (boost ? THREAD_PRIORITY_ABOVE_NORMAL : THREAD_PRIORITY_NORMAL)) std::abort();
        sink.fetch_add(work(i));
        scope.release();
        std::cout << (boost ? "B " : "A ") <<
            std::chrono::duration<double, std::milli>(Clock::now() - start).count() << '\n';
    }
    stop = true;
    for (auto& thread : busy) thread.join();
    return priority() == THREAD_PRIORITY_NORMAL ? 0 : 7;
}
