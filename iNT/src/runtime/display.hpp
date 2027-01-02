#pragma once
#include "../guest/present.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <future>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace iuwp {
// Only the host panel reader sets this stamp on a desktop frame.
struct BootFrameStamp {
    uint32_t pid, version, token, surface, sequence;
    uint32_t epoch = 0; // First visible sequence after a clear or a change of compositor.
};
struct Frame {
    uint32_t width, height;
    std::vector<uint8_t> bgra;
    uint32_t layers = 1;
    IuwpList list{};
    std::vector<uint8_t> edges{};
    std::optional<IuwpImeCaret> imeCaret;
    std::function<bool(uint8_t*, size_t)> copyScanout;
    std::shared_ptr<void> sharedTexture{}; // Host-owned DXGI NT handle, never a guest address.
    // The consumer can veto recycling when it cannot fence a shared copy.
    std::shared_ptr<std::atomic_bool> allowSharedReuse{};
    uint64_t adapterLuid = 0, gpuTicket = 0;
    bool empty() const { return bgra.empty() && !sharedTexture; }

    // Host-only partial edge texture. Positive rows are above the list,
    // negative rows below. Zero preserves UIKit's two-band wire format.
    int recoveredRows = 0;
    uint32_t retainedFrame = 0, retainedBase = 0;
    uint64_t retainedStamp = 0, retainedBaseStamp = 0, changedLayers = 0;
    // Full-width scroll subtree, including both bands outside its viewport.
    std::vector<uint8_t> listTexture{};
    BootFrameStamp boot{};
    bool metalDrawable = false;
    // Only published after Vulkan has enqueued its signal. A missing signal
    // requires the ordinary completion wait, including failed submissions.
    std::shared_future<bool> signalQueued{};
    std::shared_ptr<void> producerFence{};
    // System snapshots carry a duplicated NT timeline handle. The producer
    // has already submitted its signal before publishing the ticket.
    std::shared_ptr<void> sharedFenceHandle{};
    uint64_t producerValue = 0;
    std::shared_future<bool> renderReady{};
    uint32_t renderToken = 0;
    uint64_t profileSequence = 0; // Host-only correlation across the presentation queue.
    bool capturedVariedRGB = false; // Verified on a copy of the same GPU ticket.

    bool variedBootRGB() const {
        if (!boot.sequence || !boot.surface || !width || !height || width > 16384 || height > 16384 ||
            bgra.size() != uint64_t(width) * height * 4) return false;
        // A change in alpha alone does not distinguish visible content.
        for (size_t n = 4; n < bgra.size(); n += 4)
            if (std::memcmp(bgra.data(), bgra.data() + n, 3)) return true;
        return false;
    }

    int listShiftFrom(const Frame& previous) const {
        int dy = int(previous.list.down) - int(list.down);
        return dy ? dy : int(list.up) - int(previous.list.up);
    }

    // A wheel or live pan can reverse before UIKit captures offscreen rows.
    // Reuse only displayable pixels from the last confirmed frame, never
    // another preview. A changed overlay disables list geometry at submit.
    void recoverListRows(const Frame& previous) {
        if (sharedTexture || previous.sharedTexture || !edges.empty() ||
            width != previous.width || height != previous.height ||
            !(list.up || list.down) || !(previous.list.up || previous.list.down)) return;
        int dy = listShiftFrom(previous);
        if (!dy) return;
        int first = std::max(int(list.top), int(previous.list.top) + dy);
        int last = std::min(int(list.bottom), int(previous.list.bottom) + dy);
        if (last - first < std::max(2, int(list.bottom - list.top) / 2)) return;
        int seam = dy < 0 ? int(list.top) : int(list.bottom);
        int available = dy < 0 ? seam - dy - int(previous.list.top)
                               : int(previous.list.bottom) + dy - seam;
        int rows = std::min(available, int(iuwp_edge_rows(list, height, dy < 0)));
        if (rows <= 0) return;
        size_t pitch = size_t(width) * 4;
        auto current = bgra.data() + first * pitch;
        auto old = previous.bgra.data() + (first - dy) * pitch;
        // Reject stale offsets, mismatched cells and featureless overlap.
        if (std::memcmp(current, old, (last - first) * pitch) ||
            !std::memcmp(current, current + pitch, (last - first - 1) * pitch)) return;
        auto source = previous.bgra.data() + (seam - dy - (dy < 0 ? rows : 0)) * pitch;
        edges.assign(source, source + rows * pitch);
        recoveredRows = dy < 0 ? rows : -rows;
    }

    struct EdgeBand { int source, destination, rows; };
    EdgeBand edgeBand(int shift) const {
        if (edges.empty() || !shift) return {};
        int above = recoveredRows ? std::max(0, recoveredRows) : int(iuwp_edge_rows(list, height, 1));
        if (shift > 0) {
            int rows = std::min(above, shift);
            return {above - rows, int(list.top) + shift - rows, rows};
        }
        int below = recoveredRows ? std::max(0, -recoveredRows) : int(iuwp_edge_rows(list, height, 0));
        return {above, int(list.bottom) + shift, std::min(below, -shift)};
    }

    // ioswine layer_scene.h texture draws with unit opacity and full UVs.
    // Keep the original stack until a CPU consumer actually needs pixels.
    void flatten() {
        if (sharedTexture || layers == 1) return;
        size_t bytes = size_t(width) * height * 4;
        for (size_t offset = bytes; offset < bgra.size(); offset += bytes) {
            for (size_t i = 0; i < bytes; i += 4) {
                auto src = bgra.data() + offset + i;
                unsigned inverse = 255 - src[3];
                for (unsigned c = 0; c < 4; ++c) {
                    unsigned v = src[c] + (bgra[i + c] * inverse + 127) / 255;
                    bgra[i + c] = uint8_t(v > 255 ? 255 : v);
                }
            }
        }
        bgra.resize(bytes);
        layers = 1;
        retainedFrame = 0;
        retainedStamp = 0;
    }
};
using Present = std::function<void(Frame)>;
using PlayAudio = std::function<int(uint32_t, std::span<const float>)>;
using ClearTexture = std::function<bool(uint32_t, uint32_t, IuwpClearColor, std::span<uint8_t>)>;
using GpuScanout = std::function<bool(uint32_t, Frame&)>;
using GpuCommand = std::function<uint32_t(uint32_t, uint32_t, uint32_t, std::span<const uint8_t>,
                                          uint32_t, uint32_t, std::span<uint8_t>)>;

// Borrowed from the desktop while its guest is running. Only the guest
// scheduler touches Mach queues. A host wake carries no input data.
struct InputWake {
    void* event = nullptr;
    std::atomic<bool> pending{false};
};

// Each session has one producer, either Win32 or a capture script. Preserve
// minimize/restore pairs even when UIKit spends seconds rendering a frame.
class SceneVisibility {
    std::atomic<uint64_t> requested{0};
    std::atomic<bool> closing{false};
    uint64_t sent = 0; // Guest thread only, including the display polls.
    bool backgroundAcknowledged = false;
public:
    static constexpr uint64_t closeTimeoutMs = 12000;
    enum class ClosePhase { delivery, background, exit };
    void show(bool visible) {
        if (closing) return;
        auto count = requested.load();
        bool wasVisible = !(count & 1);
        if (visible != wasVisible) requested = count + 1;
    }
    void close() {
        show(false);
        closing = true;
    }
    // Wait for UIKit to observe the previous change before sending another.
    bool pending(bool background) const {
        return background == bool(sent & 1) && sent != requested.load();
    }
    void delivered() { ++sent; }
    bool terminateInBackground() const {
        return closing && (sent & 1) && sent == requested.load();
    }
    bool acknowledgeCloseBackground() {
        if (!terminateInBackground()) return false;
        backgroundAcknowledged = true;
        return true;
    }
    ClosePhase closePhase() const {
        if (backgroundAcknowledged) return ClosePhase::exit;
        return terminateInBackground() ? ClosePhase::background : ClosePhase::delivery;
    }
};

// Captures may finish while UIKit is still applying a transition from the
// last input. Count a fresh, bounded interval for each observed close phase.
class CaptureCloseDeadline {
    uint64_t phaseStart = 0;
    SceneVisibility::ClosePhase phase = SceneVisibility::ClosePhase::delivery;
public:
    void start(uint64_t now) { phaseStart = now; }
    bool expired(uint64_t now, SceneVisibility::ClosePhase current) {
        if (now - phaseStart >= SceneVisibility::closeTimeoutMs) return true;
        if (current != phase) {
            phase = current;
            phaseStart = now;
        }
        return false;
    }
};
using PollPointer = std::function<std::optional<IuwpPointer>()>;
// A clipboard action travels with a host shortcut. Only the IuwpInput
// subobject crosses the guest boundary. There is no ambient clipboard API.
struct ClipboardAction {
    std::function<bool(std::u16string_view)> copy;
    std::function<std::optional<std::u16string>()> paste;
};
inline bool writesClipboard(uint32_t key) {
    return key == IUWP_KEY_COPY || key == IUWP_KEY_CUT || key == IUWP_KEY_EXPORT_BOARD;
}
inline bool readsClipboard(uint32_t key) {
    return key == IUWP_KEY_PASTE || key == IUWP_KEY_IMPORT_BOARD;
}
using TakeDocuments = std::function<std::vector<std::string>()>;
struct PendingInput : IuwpInput {
    ClipboardAction clipboard;
    TakeDocuments documents;
};
using PollInput = std::function<std::optional<PendingInput>()>;
// Only staged guest paths cross into the display service.
// A missing filter signals a rejected mode. An empty filter permits any file.
struct PickFilter {
    std::string_view types;
    bool photo = false;
    bool multiple = false;
};
using PickDocument = std::function<std::vector<std::string>(std::optional<PickFilter>)>;

inline bool validDocumentTypes(std::string_view types) {
    if (types.empty()) return true;
    bool start = true;
    for (char c : types) {
        if (c == ';') {
            if (start) return false;
            start = true;
        } else {
            if (!(c >= 'a' && c <= 'z') && !(c >= 'A' && c <= 'Z') && !(c >= '0' && c <= '9') &&
                c != '-' && c != '_' && c != '+' && !(c == '.' && !start)) return false;
            start = false;
        }
    }
    return !start;
}

// Logical window bounds in points and the corresponding pixel scale.
// A command-line launch has no window unless a display is explicitly supplied.
struct Display {
    float width = 0, height = 0, scale = 1;
    bool available() const {
        return width > 0 && height > 0 && scale > 0 &&
               std::isfinite(width * scale) && std::isfinite(height * scale);
    }
};
} // namespace iuwp
