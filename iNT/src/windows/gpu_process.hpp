// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "gpu_broker.hpp"

namespace iuwp::gpu {
inline int runWorker(int argc, wchar_t** argv) {
    if (argc != 6) return 125;
    try {
        Handles handles{};
        for (size_t i = 0; i < handles.size(); ++i) {
            wchar_t* end = nullptr;
            handles[i] = std::wcstoull(argv[2 + i], &end, 10);
            if (!handles[i] || *end) return 125;
        }
        Channel channel(handles);
        auto& box = channel.box();
        Broker broker(systemBridgePath(), box);
        // The first signal completes startup. Subsequent signals publish
        // the reply before waiting for the next serialized request.
        while (SignalObjectAndWait(channel.replyEvent(), channel.requestEvent(), INFINITE, FALSE) == WAIT_OBJECT_0) {
            if (box.request.op == stop) {
                box.reply = {1};
                return SetEvent(channel.replyEvent()) ? 0 : 125;
            }
            box.reply = broker.dispatch(box);
        }
    } catch (const std::exception& e) { std::fprintf(stderr, "gpu-host: %s\n", e.what()); }
    return 125;
}

class Worker {
    Handle job{CreateJobObjectW(nullptr, nullptr)}, process;
    std::array<std::shared_ptr<void>, scanoutSlots> imports;
    std::array<uint64_t, scanoutSlots> generations{};
    std::shared_ptr<void> timeline;
    std::shared_ptr<std::atomic_bool> reusable = std::make_shared<std::atomic_bool>(true);
    static void check(bool ok) { if (!ok) throw std::runtime_error("cannot start GPU worker"); }
    std::shared_ptr<void> duplicate(uintptr_t remote) const {
        HANDLE local = nullptr;
        if (!DuplicateHandle(process.get(), reinterpret_cast<HANDLE>(remote), GetCurrentProcess(),
                             &local, 0, FALSE, DUPLICATE_SAME_ACCESS)) return {};
        return {local, Close{}};
    }
public:
    std::shared_ptr<Channel> channel = std::make_shared<Channel>();
    Worker() {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        check(job && SetInformationJobObject(job.get(), JobObjectExtendedLimitInformation, &limits, sizeof limits));
        Handles inherited{};
        auto copies = channel->inherit(inherited);
        SIZE_T size = 0;
        InitializeProcThreadAttributeList(nullptr, 2, 0, &size);
        std::vector<uint8_t> storage(size);
        auto list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
        check(InitializeProcThreadAttributeList(list, 2, 0, &size));
        std::unique_ptr<std::remove_pointer_t<decltype(list)>, decltype(&DeleteProcThreadAttributeList)>
            cleanup(list, DeleteProcThreadAttributeList);
        HANDLE owner = job.get();
        check(UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherited.data(),
                                        sizeof inherited, nullptr, nullptr));
        check(UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_JOB_LIST, &owner, sizeof owner, nullptr, nullptr));
        std::wstring host(32768, 0), cmd = L"iuwp --gpu-worker";
        auto n = GetModuleFileNameW(nullptr, host.data(), DWORD(host.size()));
        check(n && n < host.size());
        host.resize(n);
        for (auto h : inherited) cmd += L" " + std::to_wstring(h);
        STARTUPINFOEXW startup{};
        startup.StartupInfo.cb = sizeof startup;
        startup.lpAttributeList = list;
        PROCESS_INFORMATION pi{};
        check(CreateProcessW(host.c_str(), cmd.data(), nullptr, nullptr, TRUE,
                             EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW, nullptr, nullptr, &startup.StartupInfo, &pi));
        Handle thread(pi.hThread);
        process.reset(pi.hProcess);
        HANDLE wait[] = {channel->replyEvent(), pi.hProcess};
        check(WaitForMultipleObjects(2, wait, FALSE, 30000) == WAIT_OBJECT_0 && channel->box().luid);
        if (channel->box().sharedFence) timeline = duplicate(channel->box().sharedFence);
    }
    // Exercise the real clear/readback path before the burst of daemon
    // launches. The probe owns no presentation ticket or guest resources.
    bool probeClear() {
        Client probe(channel);
        const IuwpClearColor color{1, 0, 0, 1};
        std::array<uint8_t, 4> pixel{};
        auto result = probe.command({clear, 0, 0, 1, 1},
                                    {reinterpret_cast<const uint8_t*>(&color), sizeof color}, pixel);
        return result.result && pixel == std::array<uint8_t, 4>{0, 0, 255, 255};
    }
    enum class Consumer { synchronous, presentation };
    bool take(Frame& frame, Frame* capture = nullptr, Consumer consumer = Consumer::synchronous) {
        Request request{acquire};
        request.key = frame.gpuTicket;
        if (capture) {
            request.width = frame.width;
            request.height = frame.height;
            if (!request.valid() || !request.bytes()) return false;
            capture->width = request.width;
            capture->height = request.height;
            capture->boot = frame.boot;
            capture->bgra.resize(request.bytes());
        }
        // Only the panel reader issues acquire requests. A displayed frame
        // and each D3D12 flight hold a lease through fence retirement.
        for (unsigned i = 0; i < imports.size(); ++i)
            if (imports[i].use_count() <= 1) request.freeSlots |= 1u << i;
        if (!channel->box().scanout || !reusable->load()) request.freeSlots = 0;
        else request.queueWait = consumer == Consumer::presentation && !capture && timeline;
        auto reply = channel->call(request, {}, capture ? std::span(capture->bgra) : std::span<uint8_t>{});
        if (!reply.value || reply.slot > imports.size()) return false;
        std::shared_ptr<void> transient;
        auto& owner = reply.slot ? imports[reply.slot - 1] : transient;
        if (owner.use_count() > 1) return false;
        if (!owner || (reply.slot && generations[reply.slot - 1] != reply.generation)) {
            auto imported = duplicate(reply.value);
            if (!imported) return false;
            owner = std::move(imported);
            if (reply.slot) generations[reply.slot - 1] = reply.generation;
        }
        frame.sharedFenceHandle = request.queueWait ? timeline : nullptr;
        frame.producerValue = request.queueWait ? request.key : 0;
        frame.sharedTexture = owner;
        frame.allowSharedReuse = reply.slot ? reusable : nullptr;
        frame.adapterLuid = channel->box().luid;
        frame.gpuTicket = 0;
        return true;
    }
    ~Worker() {
        if (WaitForSingleObject(process.get(), 0) == WAIT_TIMEOUT && channel->call({stop}).result)
            WaitForSingleObject(process.get(), 3000);
    }
};
} // namespace iuwp::gpu
