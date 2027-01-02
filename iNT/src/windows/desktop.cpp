#ifndef WINVER
#define WINVER 0x0a00
#endif
#include "desktop.hpp"
#include "guest_frame.hpp"
#include "../runtime/mounts.hpp"
#include "window_pointer.hpp"
#include "clipboard.hpp"
#include "document.hpp"
#include "document_dialog.hpp"
#include "document_drop.hpp"
#include "window_compositor.hpp"
#include "composition_layers.hpp"
#include "performance_hud.hpp"
#include "list_texture.hpp"
#include <imm.h>
#include <atomic>
#include <bit>
#include <chrono>
#include <condition_variable>
#include <exception>
#include <memory>
#include <mutex>
#include <system_error>
#include <thread>
#include <utility>

namespace iuwp {
namespace {
[[noreturn]] void winError(const char* operation) {
    throw std::system_error(int(GetLastError()), std::system_category(), operation);
}

// Use the same volume/file identity scheme as record locks. Two libraries
// may install the same identifier, and an update replaces the bundle path.
std::wstring windowKey(const wchar_t* home) {
    HANDLE dir = CreateFileW(home, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                             nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (dir == INVALID_HANDLE_VALUE) winError("open application data directory");
    FILE_ID_INFO id{};
    bool ok = GetFileInformationByHandleEx(dir, FileIdInfo, &id, sizeof id);
    DWORD error = GetLastError();
    CloseHandle(dir);
    if (!ok) throw std::system_error(int(error), std::system_category(), "identify application data");
    std::wstring key = L"iUWP.App." + std::to_wstring(id.VolumeSerialNumber) + L".";
    constexpr wchar_t hex[] = L"0123456789abcdef";
    for (auto b : id.FileId.Identifier) {
        key += hex[b >> 4];
        key += hex[b & 15];
    }
    return key;
}

// One guest per host process. Set the identity before creating any window,
// so owned dialogs and the top-level window share the shortcut's group.
void setTaskbarIdentity(const std::wstring& key, bool trace) {
    static const HMODULE shell = LoadLibraryExW(L"shell32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!shell) return;
    using SetId = HRESULT(WINAPI*)(PCWSTR);
    using GetId = HRESULT(WINAPI*)(PWSTR*);
    auto set = std::bit_cast<SetId>(GetProcAddress(shell, "SetCurrentProcessExplicitAppUserModelID"));
    if (set && SUCCEEDED(set(key.c_str())) && trace) {
        auto get = std::bit_cast<GetId>(GetProcAddress(shell, "GetCurrentProcessExplicitAppUserModelID"));
        PWSTR actual = nullptr;
        if (get && SUCCEEDED(get(&actual)) && actual)
            std::fprintf(stderr, "desktop app-id=%ls\n", actual);
        CoTaskMemFree(actual);
    }
}

struct Desktop {
    static constexpr wchar_t className[] = L"iUWP.Desktop";
    HINSTANCE instance = GetModuleHandleW(nullptr);
    static constexpr UINT_PTR gestureTimer = PerformanceHud::timer + 1, powerTimer = gestureTimer + 1;
    WPARAM pendingGesture{};
    uint32_t pendingEpoch{};
    mirror::Frame host;
    HWND outerWindow() const { return host.handle ? host.handle : window; }
    HWND window = nullptr;
    PerformanceHud hud;
    std::wstring title;
    std::optional<DocumentDropRegistration> documentDrop;
    std::wstring key;
    std::filesystem::path iconPath;
    HICON largeIcon = nullptr, smallIcon = nullptr;
    HANDLE owner = nullptr;
    ATOM registration = 0;
    DPI_AWARENESS_CONTEXT previousDpi = nullptr;
    HANDLE changed = nullptr;
    InputWake inputWake;
    HANDLE wheelTimer = nullptr;
    bool wheelArmed = false, wheelFallback = false, frameTiming = false;
    bool wasMinimized = false;
    bool autoOrient = false, landscape = false;
    unsigned rotatedFrames = 0;
    std::atomic<bool> bootMinimized{false};
    PointerQueue pointers;
    BootPointerGate* boot = nullptr;
    bool reportedBootPaint = false;
    BootFrameStamp paintedBoot{};
    uint64_t paintedAt = 0;
    std::atomic<uint64_t> focusSession{0};
    uint64_t pendingFocus = 0;
    struct ImePlacement {
        HIMC context;
        HKL layout;
        std::optional<CANDIDATEFORM> candidate;
        COMPOSITIONFORM composition{CFS_DEFAULT, {}, {}};
        std::optional<RECT> candidateArea;
        std::optional<RECT> compositionArea;
    };
    std::optional<ImePlacement> imePlacement;
    bool placingIme = false;
    bool resetImeWhenPlaced = false;
    char16_t highSurrogate = 0;
    bool trace = false;
    bool firstPaint = true;
    WindowCompositor compositor;
    CompositionLayers composition;
    Frame image{};
    std::mutex mutex;
    std::condition_variable picked;
    std::condition_variable captureTaken;
    struct PickerRequest { std::string types; bool multiple; };
    std::optional<PickerRequest> request;
    std::vector<std::filesystem::path> selected;
    Frame pending{};
    // The guest worker polls and submits serially. Publish the number of
    // wheel events consumed with the frame, even if another frame replaces
    // it before the HWND thread wakes up.
    uint64_t polledWheels = 0, pendingWheels = 0, shownWheels = 0;
    std::atomic<bool> closing{false}, finished{false};
    SceneVisibility scene;
    bool usesUIKit = false;
    bool localPasteboard = false;
    std::atomic<uint64_t> closeDeadline{0};
    std::exception_ptr guestError, windowError;
    int status = 0;
    std::thread worker;

    void stopWorker() {
        {
            std::lock_guard lock(mutex);
            closing = true;
        }
        picked.notify_all();
        if (worker.joinable()) worker.join();
    }
    ~Desktop() {
        stopWorker();
        if (window) DestroyWindow(window);
        if (largeIcon) DestroyIcon(largeIcon);
        if (smallIcon) DestroyIcon(smallIcon);
        if (registration) UnregisterClassW(className, instance);
        if (wheelTimer) CloseHandle(wheelTimer);
        if (changed) CloseHandle(changed);
        if (inputWake.event) CloseHandle(inputWake.event);
        if (previousDpi) SetThreadDpiAwarenessContext(previousDpi);
        if (owner) {
            ReleaseMutex(owner);
            CloseHandle(owner);
        }
    }

    // Both painting and hit testing use the same integer destination rectangle.
    RECT viewport() const {
        RECT client{};
        GetClientRect(window, &client);
        if (!client.right || !client.bottom || !image.width || !image.height) return {};
        auto scale = std::min(double(client.right) / image.width, double(client.bottom) / image.height);
        LONG w = std::max(1L, std::lround(image.width * scale));
        LONG h = std::max(1L, std::lround(image.height * scale));
        LONG x = (client.right - w) / 2, y = (client.bottom - h) / 2;
        return {x, y, x + w, y + h};
    }

    void resetImePlacement() {
        // IMM notifies the window synchronously. A nested focus loss must
        // also restore any override the active call succeeds in writing.
        if (placingIme) {
            resetImeWhenPlaced = true;
            return;
        }
        auto saved = std::exchange(imePlacement, {});
        if (!saved || !window) return;
        auto context = ImmGetContext(window);
        if (!context) return;
        if (context == saved->context && GetKeyboardLayout(0) == saved->layout) {
            bool composition = !saved->compositionArea || ImmSetCompositionWindow(context, &saved->composition);
            bool candidate = !saved->candidateArea || ImmSetCandidateWindow(context, &*saved->candidate);
            if (trace && (saved->compositionArea || saved->candidateArea)) {
                std::fputs(composition && candidate ? "desktop IME caret restored\n" :
                           "desktop IME caret restore unavailable\n", stderr);
            }
        }
        ImmReleaseContext(window, context);
    }

    void placeIme() {
        if (placingIme) return;
        if (!window || !image.imeCaret || window != GetFocus() || outerWindow() != GetForegroundWindow() ||
            IsIconic(outerWindow()) || closing) {
            resetImePlacement();
            return;
        }
        auto box = viewport();
        if (box.left == box.right || box.top == box.bottom) {
            resetImePlacement();
            return;
        }
        const auto& caret = *image.imeCaret;
        double width = box.right - box.left, height = box.bottom - box.top;
        RECT area{box.left + LONG(std::floor(caret.left * width)), box.top + LONG(std::floor(caret.top * height)),
                  box.left + LONG(std::ceil(caret.right * width)), box.top + LONG(std::ceil(caret.bottom * height))};
        auto target = window;
        auto context = ImmGetContext(target);
        if (!context) return;
        placingIme = true;
        auto layout = GetKeyboardLayout(0);
        if (ImmGetOpenStatus(context)) {
            if (!imePlacement || context != imePlacement->context || layout != imePlacement->layout) {
                ImePlacement saved{context, layout};
                COMPOSITIONFORM composition{CFS_DEFAULT, {}, {}};
                if (ImmGetCompositionWindow(context, &composition)) saved.composition = composition;
                imePlacement = saved;
            }
            auto& placement = *imePlacement;
            if (!placement.candidate) {
                CANDIDATEFORM old{};
                if (ImmGetCandidateWindow(context, 0, &old)) placement.candidate = old;
            }
            bool placeComposition = !placement.compositionArea || !EqualRect(&area, &*placement.compositionArea);
            bool placeCandidate = placement.candidate &&
                (!placement.candidateArea || !EqualRect(&area, &*placement.candidateArea));
            if (placeComposition || placeCandidate) {
                COMPOSITIONFORM composition{CFS_POINT, {area.left, area.bottom}, {}};
                CANDIDATEFORM candidate{0, CFS_EXCLUDE, {area.left, area.top}, area};
                if (placeComposition && ImmSetCompositionWindow(context, &composition))
                    placement.compositionArea = area;
                if (placeCandidate && ImmSetCandidateWindow(context, &candidate))
                    placement.candidateArea = area;
                if (trace) std::fprintf(stderr, "desktop IME caret %ld,%ld,%ld,%ld composition=%d candidate=%d\n",
                                        area.left, area.top, area.right, area.bottom,
                                        placement.compositionArea && EqualRect(&area, &*placement.compositionArea),
                                        placement.candidateArea && EqualRect(&area, &*placement.candidateArea));
            }
        }
        ImmReleaseContext(target, context);
        placingIme = false;
        if (std::exchange(resetImeWhenPlaced, false)) resetImePlacement();
    }

    // The guest worker publishes the last consumed position with its frame.
    // Contact IDs can be reused, so distinguish consecutive presses too.
    struct DragSample {
        uint64_t press = 0;
        IuwpPointer point{};
        void consume(IuwpPointer p) {
            if (p.phase == IUWP_POINTER_DOWN) ++press;
            point = p;
        }
    };
    DragSample polledDrag, pendingDrag;
    uint64_t currentPress = 0;
    PointerPosition latestPoint{};
    std::optional<PointerPosition> listStart;
    ComposedPan composedPan;
    bool layerServer = false, asyncList = false, coveredMove = false;
    BOOL animateDrag = TRUE;
    int shift = 0;
    struct WheelMotion {
        int from;
        double target, base;
        WheelBatch batch;
        PointerPosition point;
        std::chrono::steady_clock::time_point start;
    };
    std::optional<WheelMotion> wheelMotion;

    void tracePreview() const {
        if (!trace || !shift || !composition.committedFrame()) return;
        auto timestamp = std::chrono::steady_clock::now().time_since_epoch();
        std::fprintf(stderr, "desktop DirectComposition preview commit=%lld shift=%d upload=%zu\n",
            (long long)std::chrono::duration_cast<std::chrono::microseconds>(timestamp).count(),
            shift, composition.uploadBytes());
    }
    void setShift(int value, bool input = false, unsigned animationMs = 0) {
        if (shift == value) return;
        shift = value;
        // A visible retained tree needs only a transform transaction. Do
        // not wait for low-priority WM_PAINT behind a stream of moves or
        // clear the underlying HWND on every pointer sample.
        if (input && composition.canAnimateList(image, shift) &&
            composition.paint(window, viewport(), image, shift, trace, animationMs, coveredMove && animateDrag)) {
            if (asyncList) composedPan.painted(currentPress, image, shift,
                coveredMove && (!layerServer || composition.listAttached()));
            tracePreview();
            return;
        }
        InvalidateRect(window, nullptr, FALSE);
    }
    void stopWheelClock() {
        if (wheelArmed) CancelWaitableTimer(wheelTimer);
        if (wheelFallback) KillTimer(window, 3);
        wheelArmed = wheelFallback = false;
    }
    void endPreview() {
        composedPan.reset();
        coveredMove = false;
        listStart.reset();
        if (!wheelMotion && !shift) return;
        if (wheelMotion) {
            stopWheelClock();
            wheelMotion.reset();
        }
        KillTimer(window, 2);
        setShift(0);
    }
    static double wheelTarget(const Frame& frame, double previous, float delta) {
        const auto& list = frame.list;
        int limit = int(list.bottom - list.top) / 12;
        return std::clamp(previous - delta * frame.height,
                          -double(std::min(limit, int(list.up))),
                          double(std::min(limit, int(list.down))));
    }
    bool keepWheelPreview(const Frame& next, uint64_t wheels) {
        // A previous layout refresh may land while the next detent is
        // still queued. Apply its pixels without snapping the list back.
        const auto& a = image.list;
        const auto& b = next.list;
        if (!wheelMotion || image.width != next.width || image.height != next.height) return false;
        if (wheels == shownWheels)
            return a.top == b.top && a.bottom == b.bottom && a.up == b.up && a.down == b.down;
        // A new frame incorporated earlier detents but not the last batch.
        // Rebase only one known batch at the same target. The title may
        // have collapsed, changing both the viewport and available travel.
        auto& motion = *wheelMotion;
        float y = motion.point.y * next.height;
        if (motion.batch.sequence != wheels + 1 || y < b.top || y >= b.bottom) return false;
        motion.base = 0;
        motion.target = wheelTarget(next, motion.base, motion.batch.delta);
        if (!motion.target) return false;
        stopWheelClock();
        // Do not interpolate from the previous frame after rebasing.
        motion.from = int(std::lround(motion.target));
        setShift(motion.from);
        return true;
    }
    bool continueDrag(const Frame& next, const DragSample& drag) {
        if (!listStart || (!next.list.up && !next.list.down)) return false;
        // A refresh from before DOWN can only preserve the same viewport.
        if (drag.press != currentPress)
            return image.width == next.width && image.height == next.height &&
                   image.list.top == next.list.top && image.list.bottom == next.list.bottom &&
                   image.list.up == next.list.up && image.list.down == next.list.down;
        if (drag.point.phase != IUWP_POINTER_DOWN && drag.point.phase != IUWP_POINTER_MOVE)
            return false;
        // Rebase to the guest's position, never apply its movement twice.
        // Normalized coordinates also work on half-size live pan frames.
        listStart = PointerPosition{drag.point.x, drag.point.y};
        return true;
    }
    void advanceWheel() {
        if (!wheelMotion) return; // a timer message may already be queued
        using namespace std::chrono;
        const auto& motion = *wheelMotion;
        auto elapsed = duration<double, std::milli>(steady_clock::now() - motion.start).count();
        // Show the first of nine steps immediately. Anchor subsequent
        // deadlines to the input time so late paints cannot accumulate drift.
        constexpr double interval = 1000. / 60;
        double left = std::max(0., 1. - (elapsed + interval) / (9 * interval));
        int target = int(std::lround(motion.target));
        setShift(int(std::lround(target + (motion.from - target) * left * left)));
        if (shift == target) {
            // Even a zero shift may reverse a wheel frame still being drawn.
            // Keep the batch until its frame or the safety timeout arrives.
            stopWheelClock();
            return;
        }
        if (wheelFallback) return;
        if (wheelTimer) {
            double next = (std::floor(elapsed / interval) + 1) * interval;
            LARGE_INTEGER due{};
            due.QuadPart = -LONGLONG(std::ceil((next - elapsed) * 10000.)); // relative 100 ns units
            wheelArmed = SetWaitableTimer(wheelTimer, &due, 0, nullptr, nullptr, FALSE) != FALSE;
            if (wheelArmed) return;
        }
        wheelFallback = SetTimer(window, 3, 15, nullptr) != 0;
        if (!wheelFallback) setShift(target);
    }
    void preview(unsigned phase, PointerPosition point) {
        const auto& list = image.list;
        latestPoint = point;
        if (phase == IUWP_POINTER_DOWN) {
            ++currentPress;
            endPreview();
            float y = point.y * image.height;
            if (y >= list.top && y < list.bottom && point.x > .08f && point.x < .92f) {
                listStart = point;
                if (composition.enabled) SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animateDrag, 0);
            }
            return;
        }
        if (!listStart) return;
        int dy = std::lround((point.y - listStart->y) * image.height);
        int dx = std::lround((point.x - listStart->x) * image.width);
        if (std::abs(dx) > 8 && std::abs(dx) >= std::abs(dy)) return endPreview();
        int limit = int(list.bottom - list.top) / 12;
        int delta = std::clamp(dy, -std::min(limit, int(list.up)), std::min(limit, int(list.down)));
        if (std::abs(dy) < 10) delta = 0;
        coveredMove = phase == IUWP_POINTER_MOVE && delta && delta == dy;
        if (asyncList) {
            if (!coveredMove) composedPan.reset();
            else if (shift == delta && !composedPan.frameFor(currentPress))
                InvalidateRect(window, nullptr, FALSE);
        }
        setShift(delta, true);
        if (phase == IUWP_POINTER_UP) {
            listStart.reset();
            if (shift && !SetTimer(window, 2, 1200, nullptr)) endPreview();
        }
    }

    bool drawClient(HDC dc, const RECT& area) {
        if (image.sharedTexture || (image.gpuTicket && !image.sharedTexture)) return false;
        Frame flattened;
        if (composition.enabled && image.layers > 1) {
            // The paint/print fallback cannot consume the retained visual tree.
            flattened = image;
            flattened.flatten();
        } else compositor.flatten(image);
        const auto& frame = flattened.bgra.empty() ? image : flattened;
        if (image.empty()) {
            // A cold dyld launch can take several seconds. Keep the client
            // responsive and show activity until the first guest frame.
            RECT client{};
            GetClientRect(window, &client);
            FillRect(dc, &area, GetSysColorBrush(COLOR_WINDOW));
            auto dpi = GetDpiForWindow(window);
            LONG width = std::min(client.right / 2, LONG(MulDiv(160, dpi, USER_DEFAULT_SCREEN_DPI)));
            LONG height = MulDiv(3, dpi, USER_DEFAULT_SCREEN_DPI);
            LONG x = (client.right - width) / 2, y = (client.bottom - height) / 2;
            RECT track{x, y, x + width, y + height};
            FillRect(dc, &track, GetSysColorBrush(COLOR_3DFACE));
            int phase = int(GetTickCount64() % 2000);
            track.left += MulDiv(width * 3 / 4, std::min(phase, 2000 - phase), 1000);
            track.right = track.left + width / 4;
            FillRect(dc, &track, GetSysColorBrush(COLOR_HIGHLIGHT));
            return false;
        }
        auto r = viewport();
        bool drawn = false;
        if (!IsRectEmpty(&r)) {
            BITMAPINFO info{};
            info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            info.bmiHeader.biWidth = LONG(frame.width);
            info.bmiHeader.biHeight = -LONG(frame.height); // top-down BGRA
            info.bmiHeader.biPlanes = 1;
            info.bmiHeader.biBitCount = 32;
            info.bmiHeader.biCompression = BI_RGB;
            SetStretchBltMode(dc, HALFTONE);
            SetBrushOrgEx(dc, 0, 0, nullptr);
            // For GDI and PrintWindow, translate just the clipped band in
            // a temporary copy. Never feed a preview back into the cache.
            const auto* pixels = frame.bgra.data();
            std::vector<uint8_t> previewPixels;
            if (shift) {
                previewPixels = frame.bgra;
                size_t pitch = size_t(frame.width) * 4;
                auto edge = frame.edgeBand(shift);
                for (int y = int(frame.list.top); y < int(frame.list.bottom); ++y) {
                    auto row = previewPixels.data() + y * pitch;
                    int src = y - shift;
                    if (src >= int(frame.list.top) && src < int(frame.list.bottom))
                        std::memcpy(row, pixels + src * pitch, pitch);
                    else if (y >= edge.destination && y < edge.destination + edge.rows)
                        std::memcpy(row, frame.edges.data() + (edge.source + y - edge.destination) * pitch, pitch);
                    else for (size_t x = 0; x < pitch; x += 4)
                        std::memcpy(row + x, pixels + frame.list.top * pitch, 4);
                }
                pixels = previewPixels.data();
            }
            // Premultiplied RGB is already composited over black.
            auto lines = StretchDIBits(dc, r.left, r.top, r.right - r.left, r.bottom - r.top,
                                       0, 0, int(frame.width), int(frame.height), pixels,
                                       &info, DIB_RGB_COLORS, SRCCOPY);
            drawn = lines > 0;
            ExcludeClipRect(dc, r.left, r.top, r.right, r.bottom);
        }
        FillRect(dc, &area, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
        return drawn;
    }

    void paint() {
        const auto paintStart = image.profileSequence ? std::chrono::steady_clock::now() :
            std::chrono::steady_clock::time_point{};
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(window, &ps);
        const auto bounds = viewport();
        const bool gpuOnly = bool(image.sharedTexture) && image.bgra.empty();
        bool composed = dc && !(image.gpuTicket && !image.sharedTexture) &&
                        composition.paint(window, bounds, image, shift, trace);
        if (asyncList) composedPan.painted(currentPress, image, shift,
            composed && coveredMove && (!layerServer || composition.listAttached()));
        if (!composed) {
            composition.hide(trace);
            // A failed composition device cannot display a handle-only frame.
            // Request CPU frames from the application on subsequent presents.
            if (dc && !IsRectEmpty(&bounds) && image.allowSharedReuse)
                image.allowSharedReuse->store(false);
        }
        bool hardware = !gpuOnly && !composed && dc && compositor.paint(window, dc, bounds, image, shift);
        if (trace && shift) {
            std::fprintf(stderr, "desktop list preview shift=%d\n", shift);
            if (composed) tracePreview();
        }
        if (trace && !image.empty())
            std::fprintf(stderr, "desktop paint %ux%u layers=%u backend=%s upload=%zu\n",
                         image.width, image.height, image.layers,
                         composed ? (composition.usingD3D12() ? "d3d12" : "dcomp") : hardware ? "d2d" : gpuOnly ? "shared" : "cpu",
                         composed ? composition.uploadBytes() : hardware ? compositor.uploadBytes() : 0);
        if (trace && image.retainedFrame)
            std::fprintf(stderr, "desktop retained frame=%u base=%u changed=%llx\n",
                         image.retainedFrame, image.retainedBase,
                         static_cast<unsigned long long>(image.changedLayers));
        bool drawn = composed || hardware;
        if (composed) FillRect(dc, &ps.rcPaint, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
        else if (!gpuOnly && dc && !hardware) drawn = drawClient(dc, ps.rcPaint);
        RECT painted{};
        const bool ended = EndPaint(window, &ps);
        if (hud.pending && ended && drawn && !IsIconic(outerWindow()) && IntersectRect(&painted, &bounds, &ps.rcPaint)) {
            hud.pending = false;
            ++hud.frames;
            hud.backend = composed ? (composition.usingD3D12() ? L"D3D12" : L"DComp") : hardware ? L"D2D" : L"CPU";
        }
        if (trace && firstPaint && ended && drawn && !image.empty() &&
            IntersectRect(&painted, &bounds, &ps.rcPaint) && !IsIconic(outerWindow()) && IsWindowVisible(window)) {
            LARGE_INTEGER stamp{};
            QueryPerformanceCounter(&stamp);
            std::fprintf(stderr, "\niUWP first-paint-qpc=%lld\n", stamp.QuadPart);
            firstPaint = false;
        }
        if (image.profileSequence && ended && drawn) {
            using namespace std::chrono;
            const auto now = steady_clock::now();
            std::fprintf(stderr, "\niNTPaint %llu %lld %lld %s\n", image.profileSequence,
                         (long long)duration_cast<nanoseconds>(now.time_since_epoch()).count(),
                         (long long)duration_cast<nanoseconds>(now - paintStart).count(),
                         composed ? (composition.usingD3D12() ? "d3d12" : "dcomp") : hardware ? "d2d" : "cpu");
        }
        if (ended && boot && drawn && IntersectRect(&painted, &bounds, &ps.rcPaint) &&
            !IsIconic(outerWindow()) && IsWindowVisible(window)) {
            const auto& stamp = image.boot;
            if (paintedBoot.epoch != stamp.epoch || (!stamp.epoch && paintedBoot.sequence != stamp.sequence)) {
                paintedAt = GetTickCount64();
            }
            if (trace && stamp.sequence && stamp.sequence != paintedBoot.sequence) {
                if (composed && image.sharedTexture)
                    std::fprintf(stderr, "\nsystem-gpu painted pid=%u sequence=%u surface=%u "
                        "luid=%llx backend=%s upload=%zu\n", stamp.pid, stamp.sequence,
                        stamp.surface, static_cast<unsigned long long>(image.adapterLuid),
                        composition.usingD3D12() ? "d3d12" : "dcomp", composition.uploadBytes());
                std::fprintf(stderr, "\nwindow-scanout pid=%u version=%u token=%u surface=%u "
                             "sequence=%u tick=%llu\n", stamp.pid, stamp.version, stamp.token, stamp.surface,
                             stamp.sequence, static_cast<unsigned long long>(GetTickCount64()));
            }
            paintedBoot = stamp;
            if (trace && !reportedBootPaint &&
                (image.sharedTexture ? composed && image.capturedVariedRGB : image.variedBootRGB())) {
                std::fprintf(stderr, "\nsystem-paint pid=%u version=%u token=%u surface=%u "
                             "size=%ux%u sequence=%u\n", stamp.pid, stamp.version, stamp.token, stamp.surface,
                             image.width, image.height, stamp.sequence);
                reportedBootPaint = true;
            }
        }
        if (frameTiming && wheelMotion) {
            auto elapsed = std::chrono::steady_clock::now() - wheelMotion->start;
            std::fprintf(stderr, "iUWPWheel %lld %d\n",
                (long long)std::chrono::duration_cast<std::chrono::microseconds>(elapsed).count(), shift);
        }
    }

    void printClient(HDC dc) {
        // Keep the caller's clip region, brush origin and stretch mode intact.
        // Printing a complete snapshot must not validate a pending WM_PAINT.
        RECT client{};
        if (!dc || !GetClientRect(window, &client)) return;
        int saved = SaveDC(dc);
        if (saved && !image.sharedTexture && !(image.gpuTicket && !image.sharedTexture)) {
            drawClient(dc, client);
            RestoreDC(dc, saved);
        }
    }

    void cancelContact() {
        highSurrogate = 0;
        auto ids = pointers.activeContacts();
        if (!ids.empty()) {
            endPreview();
            for (auto id : ids) pointers.push(IUWP_POINTER_CANCEL, id);
            if (boot && boot->inputReady) boot->inputReady();
        }
        if (GetCapture() == window) ReleaseCapture();
    }

    void wheel(WPARAM buttons, LPARAM location) {
        if (!usesUIKit || finished || closing || image.empty() ||
            (GET_KEYSTATE_WPARAM(buttons) & (MK_CONTROL | MK_SHIFT | MK_LBUTTON))) return;
        const auto& list = image.list;
        POINT pos{GET_X_LPARAM(location), GET_Y_LPARAM(location)};
        if (!ScreenToClient(window, &pos)) return;
        auto r = viewport();
        LONG w = r.right - r.left, h = r.bottom - r.top;
        auto point = mapPointer(w, h, w, h, pos.x - r.left, pos.y - r.top, false);
        if (!point) return;
        UINT lines = 3;
        SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &lines, 0);
        // Keep a line the same size when a large navigation title collapses.
        float delta = -float(GET_WHEEL_DELTA_WPARAM(buttons)) / WHEEL_DELTA * std::min(lines, 40u) / 40;
        WheelBatch batch{};
        if (!pointers.wheel(*point, delta, &batch)) return;
        if (point->y * image.height < list.top || point->y * image.height >= list.bottom) return;
        // The guest owns the final position. Reuse the bounded list texture
        // until UIKit can lay out and submit the newly visible cells.
        if (wheelMotion && (point->x != wheelMotion->point.x || point->y != wheelMotion->point.y))
            return endPreview();
        // Apply the coalesced displacement once, before clipping. Otherwise
        // opposite partial detents near a boundary accumulate rounding drift.
        double base = wheelMotion ? (batch.sequence == wheelMotion->batch.sequence
                                     ? wheelMotion->base : wheelMotion->target) : shift;
        double target = wheelTarget(image, base, batch.delta);
        if (target == base && !wheelMotion) return;
        if (!SetTimer(window, 2, 1200, nullptr)) return endPreview();
        stopWheelClock();
        wheelMotion = WheelMotion{shift, target, base, batch, *point, std::chrono::steady_clock::now()};
        BOOL animate = TRUE;
        SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animate, 0);
        int destination = int(std::lround(target));
        if (animate && destination != shift && composition.canAnimateList(image, destination)) {
            setShift(destination, true, 150);
        } else if (animate && std::abs(target - shift) >= 3) {
            if (!wheelTimer) wheelTimer = CreateWaitableTimerExW(nullptr, nullptr,
                CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_MODIFY_STATE | SYNCHRONIZE);
            advanceWheel();
        } else setShift(destination);
    }

    std::optional<uint64_t> bootMessageTime() const {
        if (closing || finished || GetFocus() != window || GetForegroundWindow() != outerWindow() ||
            !IsWindowVisible(window) || IsIconic(outerWindow())) return {};
        // A queued DOWN may predate the paint or subscription. Reconstruct
        // its timestamp across the 32-bit message clock's wrap.
        auto now = GetTickCount64();
        auto age = DWORD(now) - DWORD(GetMessageTime());
        if (age > now) return {};
        return now - age;
    }

    // Input uses viewport coordinates and the guest queue, independent of whether
    // the current drawable lives in CPU memory or a shared GPU texture.
    bool acceptsPointer() {
        if (!boot) return true;
        auto time = bootMessageTime();
        if (!time || !boot->accept(pointers, paintedBoot.epoch, paintedAt, *time)) return false;
        if (GetCapture() == window && !pointers.contact()) ReleaseCapture();
        return true;
    }

    void pointer(UINT message, WPARAM flags, LPARAM location) {
        if (!acceptsPointer()) return cancelContact();
        if (finished || closing || image.empty()) return;
        auto r = viewport();
        POINT origin{};
        if (!ClientToScreen(window, &origin)) return cancelContact();
        OffsetRect(&r, origin.x, origin.y);
        if (auto change = windowPointer(pointers, r, message, flags, location, GetPointerInfoHistory)) {
            if (boot && boot->inputReady) boot->inputReady();
            highSurrogate = 0;
            if (change->phase == IUWP_POINTER_CANCEL || pointers.activeContacts().size() > 1) endPreview();
            else if (!boot) preview(change->phase, change->point);
        }
    }

    void mouse(UINT message, WPARAM buttons, LPARAM location) {
        if (!acceptsPointer()) return cancelContact();
        if (finished || closing || image.empty()) return;
        bool press = message == WM_LBUTTONDOWN;
        if (press ? pointers.contact().has_value() : !pointers.hasContact(1)) return;
        highSurrogate = 0;
        if (message == WM_MOUSEMOVE && !(buttons & MK_LBUTTON)) return cancelContact();
        auto r = viewport();
        LONG w = r.right - r.left, h = r.bottom - r.top;
        auto p = mapPointer(w, h, w, h, GET_X_LPARAM(location) - r.left,
                            GET_Y_LPARAM(location) - r.top, !press);
        if (!p) return cancelContact();
        if (press) {
            SetCapture(window);
            if (GetCapture() != window) return;
        }
        auto phase = press ? IUWP_POINTER_DOWN : message == WM_LBUTTONUP ? IUWP_POINTER_UP : IUWP_POINTER_MOVE;
        bool accepted = pointers.push(phase, 1, *p);
        if (accepted && boot && boot->inputReady) boot->inputReady();
        if (accepted && !boot) preview(phase, *p);
        if (!accepted || phase == IUWP_POINTER_UP) ReleaseCapture();
    }

    bool composing = false;
    bool shortcut(WPARAM vk, LPARAM flags) {
        if (finished || closing || image.empty() || GetFocus() != window) return false;
        auto down = [](int key) { return (GetKeyState(key) & 0x8000) != 0; };
        auto key = clipboard::shortcutKey(vk, down(VK_CONTROL), down(VK_MENU), down(VK_SHIFT), localPasteboard);
        if (!key) return false;
        if (key >= IUWP_KEY_LEFT) {
            if (!usesUIKit || composing || down(VK_LWIN) || down(VK_RWIN)) return false;
            highSurrogate = 0;
            if (key == IUWP_KEY_FORWARD_DELETE && (flags & (1u << 30))) return true;
            return pointers.pushKey(key);
        }
        highSurrogate = 0;
        if (flags & (1u << 30)) return true; // Don't repeat a destructive edit.
        if (key == IUWP_KEY_SELECT_ALL) return pointers.pushKey(key);

        // A slow guest may handle this shortcut after the user changes focus
        // or copies something in another app. Bind access to the initiating
        // session and clipboard version. An earlier local copy in this same
        // queue may also have completed in the meantime.
        auto current = [this, hwnd = window, session = focusSession.load(),
                        sequence = GetClipboardSequenceNumber()]() -> std::optional<DWORD> {
            if (closing || focusSession != session || GetForegroundWindow() != GetAncestor(hwnd, GA_ROOT)) return {};
            DWORD now = GetClipboardSequenceNumber();
            if (!now || !sequence) return {};
            if (now != sequence && GetClipboardOwner() != hwnd) return {};
            return now;
        };
        ClipboardAction action;
        if (readsClipboard(key)) {
            action.paste = [current, hwnd = window]() -> std::optional<std::u16string> {
                if (auto sequence = current()) return readClipboard(hwnd, *sequence);
                return {};
            };
        } else {
            action.copy = [current, hwnd = window](std::u16string_view text) {
                auto sequence = current();
                return sequence && writeClipboard(hwnd, text, *sequence);
            };
        }
        return pointers.pushKey(key, {}, std::move(action));
    }

    void character(UINT message, WPARAM value, LPARAM flags) {
        auto high = std::exchange(highSurrogate, char16_t{});
        if (finished || closing || image.empty()) return;
        uint32_t key = IUWP_KEY_TEXT;
        char16_t units[2]{};
        size_t length = 0;
        if (value == VK_BACK) key = IUWP_KEY_DELETE;
        else if (value == VK_RETURN || value == '\n') key = IUWP_KEY_RETURN;
        else if (value == VK_ESCAPE) key = IUWP_KEY_ESCAPE;
        else if (value < 0x20 || (value >= 0x7f && value <= 0x9f)) return;
        else if (message == WM_UNICHAR) {
            if (value > 0x10ffff || IS_HIGH_SURROGATE(value) || IS_LOW_SURROGATE(value)) return;
            if (value <= 0xffff) units[length++] = char16_t(value);
            else {
                value -= 0x10000;
                units[length++] = char16_t(HIGH_SURROGATE_START + (value >> 10));
                units[length++] = char16_t(LOW_SURROGATE_START + (value & 0x3ff));
            }
        } else {
            if (value > 0xffff) return;
            if (IS_HIGH_SURROGATE(value)) {
                highSurrogate = char16_t(value);
                return;
            }
            if (IS_LOW_SURROGATE(value)) {
                if (!high) return;
                units[length++] = high;
            }
            units[length++] = char16_t(value);
        }
        auto repeats = std::max(1u, unsigned(LOWORD(flags)));
        for (unsigned i = 0; i < repeats; ++i)
            if (!pointers.pushKey(key, {units, length})) break;
    }

    static LRESULT CALLBACK procedure(HWND hwnd, UINT message, WPARAM w, LPARAM l) noexcept {
        auto self = reinterpret_cast<Desktop*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (message == WM_NCCREATE) {
            self = static_cast<Desktop*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
            self->window = hwnd;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, LONG_PTR(self));
        }
        if (self) try {
            switch (message) {
            case mirror::command: {
                if (!self->host.handle || GetForegroundWindow() != self->outerWindow()) return 0;
                if (GetFocus() != hwnd) {
                    SetFocus(hwnd);
                    // The side button requires a timestamp after focus was restored.
                    if (w == mirror::power && GetFocus() == hwnd) {
                        PostMessageW(hwnd, mirror::command, w, 0);
                        return 0;
                    }
                }
                if (w == mirror::hud) self->hud.toggle(hwnd);
                if (!self->boot) return 0;
                auto time = self->bootMessageTime();
                if (!time) return 0;
                if (w >= mirror::home && w <= mirror::controlCenter) {
                    if (l == 0 && *time < self->paintedAt + self->boot->settleMs()) {
                        self->pendingGesture = w;
                        self->pendingEpoch = self->paintedBoot.epoch;
                        SetTimer(hwnd, gestureTimer, UINT(self->boot->settleMs() + 20), nullptr);
                        return 0;
                    }
                    self->boot->gesture(self->pointers, mirror::Action(w), self->paintedBoot, self->paintedAt, *time);
                } else if (w == mirror::power) {
                    self->boot->buttonKey(true, self->paintedBoot, self->paintedAt, *time);
                    SetTimer(hwnd, powerTimer, 100, nullptr);
                }
                return 0;
            }
            case WM_ERASEBKGND: return 1;
            case WM_TIMER:
                if (w == 1 && self->host.process && WaitForSingleObject(self->host.process, 0) == WAIT_OBJECT_0) {
                    PostMessageW(hwnd, WM_CLOSE, 0, 0);
                    return 0;
                }
                if (self->boot && (w == gestureTimer || w == powerTimer)) {
                    KillTimer(hwnd, w);
                    if (auto time = self->bootMessageTime()) {
                        if (w == gestureTimer) {
                            if (self->pendingGesture && self->pendingEpoch == self->paintedBoot.epoch)
                                SendMessageW(hwnd, mirror::command, std::exchange(self->pendingGesture, 0), 1);
                        } else self->boot->buttonKey(false, self->paintedBoot, self->paintedAt, *time);
                    }
                    return 0;
                }
                if (w == PerformanceHud::timer) {
                    self->hud.sample(self->composition, self->image);
                    return 0;
                }
                if (w == 4) {
                    KillTimer(hwnd, 4);
                    SetWindowTextW(hwnd, self->title.c_str());
                }
                if (w == 2) self->endPreview();
                if (w == 3 && self->wheelFallback) self->advanceWheel();
                if (self->image.empty()) InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            case WM_PAINT: self->paint(); return 0;
            case WM_PRINTCLIENT:
                if (!(l & PRF_CHECKVISIBLE) || IsWindowVisible(hwnd))
                    self->printClient(reinterpret_cast<HDC>(w));
                return 0;
            case WM_IME_STARTCOMPOSITION:
                self->composing = true;
                self->placeIme();
                break;
            case WM_IME_ENDCOMPOSITION: self->composing = false; break;
            case WM_IME_NOTIFY:
                if (w == IMN_OPENCANDIDATE) self->placeIme();
                break;
            case WM_KEYDOWN:
                if (self->host.handle && GetKeyState(VK_CONTROL) < 0 && GetKeyState(VK_MENU) >= 0) {
                    unsigned action = 0;
                    if (w == VK_OEM_PLUS || w == VK_ADD) action = mirror::larger;
                    else if (w == VK_OEM_MINUS || w == VK_SUBTRACT) action = mirror::smaller;
                    else if (w == '0') action = mirror::reset;
                    else if (w == '9') action = mirror::standard;
                    else if (self->boot && w >= '1' && w <= '4') action = mirror::home + unsigned(w - '1');
                    if (action) {
                        if (!(l & (1u << 30))) PostMessageW(action >= mirror::smaller ? self->host.handle : hwnd,
                                                          mirror::command, action, 0);
                        return 0;
                    }
                }
                if (w == VK_F7) {
                    if (!(l & (1u << 30))) self->hud.toggle(hwnd);
                    return 0;
                }
                if (!self->boot && self->shortcut(w, l)) return 0;
                if (self->boot && (w == VK_F8 || w == VK_F9) && (l & (1u << 30))) return 0;
                [[fallthrough]];
            case WM_KEYUP:
                if (w == VK_F7) return 0;
                if (self->boot && (w == VK_F8 || w == VK_F9)) {
                    auto time = self->bootMessageTime();
                    if (!time || GetKeyState(VK_CONTROL) < 0 || GetKeyState(VK_SHIFT) < 0 ||
                        GetKeyState(VK_MENU) < 0 || GetKeyState(VK_LWIN) < 0 || GetKeyState(VK_RWIN) < 0)
                        self->boot->cancelButton();
                    else if (w == VK_F8) {
                        if (self->boot->swipeKey(self->pointers, message == WM_KEYDOWN, self->paintedBoot,
                                                self->paintedAt, *time) && self->trace)
                            std::fprintf(stderr, "\nwindow-hid swipe-up sequence=%u tick=%llu\n",
                                         self->paintedBoot.sequence, (unsigned long long)GetTickCount64());
                    } else if (self->boot->buttonKey(message == WM_KEYDOWN, self->paintedBoot,
                                                   self->paintedAt, *time) && self->trace)
                        std::fprintf(stderr, "\nwindow-power short-press sequence=%u\n", self->paintedBoot.sequence);
                    return 0;
                }
                break;
            // Let the default IME window manage composition. WM_IME_CHAR
            // delivers committed UTF-16 to this Unicode window exactly once.
            case WM_CHAR: case WM_IME_CHAR: case WM_UNICHAR:
                if (message == WM_UNICHAR && w == UNICODE_NOCHAR) return TRUE;
                if (!self->boot) self->character(message, w, l);
                return 0;
            case WM_MOUSEWHEEL:
                self->wheel(w, l);
                return 0;
            // Consume the pointer stream consistently so DefWindowProc
            // does not promote the same touch into a second mouse gesture.
            case WM_POINTERENTER: case WM_POINTERLEAVE: return 0;
            case WM_POINTERDOWN: case WM_POINTERUPDATE: case WM_POINTERUP: case WM_POINTERCAPTURECHANGED:
                if (message == WM_POINTERDOWN) SetFocus(hwnd);
                self->pointer(message, w, l);
                return 0;
            case WM_LBUTTONDOWN: case WM_LBUTTONUP: case WM_MOUSEMOVE:
                if (message == WM_LBUTTONDOWN) SetFocus(hwnd);
                self->mouse(message, w, l);
                return 0;
            case WM_CLOSE:
                if (!self->key.empty()) RemovePropW(hwnd, self->key.c_str());
                if (self->usesUIKit && !self->image.empty() && !self->finished) {
                    // The window goes away immediately. Give UIKit a bounded
                    // interval to deliver scene callbacks and finish saving.
                    self->closeDeadline = GetTickCount64() + SceneVisibility::closeTimeoutMs;
                    self->scene.close();
                } else {
                    self->closing = true;
                    SetEvent(self->changed);
                }
                [[fallthrough]];
            case WM_KILLFOCUS:
                self->composing = false;
                ++self->focusSession;
                self->image.imeCaret.reset();
                self->resetImePlacement();
                [[fallthrough]];
            case WM_CANCELMODE:
                self->pendingGesture = 0;
                KillTimer(hwnd, gestureTimer);
                KillTimer(hwnd, powerTimer);
                if (self->boot) self->boot->cancelButton();
                self->endPreview();
                self->cancelContact();
                break;
            case WM_CAPTURECHANGED:
                if (self->pointers.hasContact(1)) self->cancelContact();
                break;
            case WM_SETFOCUS:
                if (self->boot) self->paintedAt = GetTickCount64();
                break;
            case WM_MOVE: self->hud.place(hwnd); break;
            case WM_SIZE: {
                self->hud.place(hwnd);
                self->bootMinimized.store(w == SIZE_MINIMIZED);
                LARGE_INTEGER restored{};
                if (self->trace && !self->key.empty()) {
                    bool minimized = w == SIZE_MINIMIZED;
                    if (std::exchange(self->wasMinimized, minimized) && !minimized)
                        QueryPerformanceCounter(&restored);
                }
                self->pendingGesture = 0;
                KillTimer(hwnd, gestureTimer);
                KillTimer(hwnd, powerTimer);
                self->paintedBoot = {};
                if (self->boot) self->boot->cancelButton();
                self->endPreview();
                self->cancelContact();
                self->scene.show(w != SIZE_MINIMIZED);
                self->placeIme();
                InvalidateRect(hwnd, nullptr, FALSE);
                if (restored.QuadPart)
                    std::fprintf(stderr, "iUWP window-size-restored-qpc=%lld\n", restored.QuadPart);
                return 0;
            }
            case WM_DPICHANGED_AFTERPARENT:
                self->updateIcons(GetDpiForWindow(hwnd));
                self->placeIme();
                return 0;
            case WM_DPICHANGED: {
                if (self->host.handle) break;
                self->updateIcons(LOWORD(w));
                auto r = reinterpret_cast<RECT*>(l);
                SetWindowPos(hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top,
                             SWP_NOZORDER | SWP_NOACTIVATE);
                self->placeIme();
                return 0;
            }
            case WM_ENDSESSION:
                if (w) {
                    self->closing = true;
                    SetEvent(self->changed);
                    self->stopWorker();
                }
                return 0;
            case WM_DESTROY:
                self->resetImePlacement();
                self->composition.hide(self->trace);
                if (self->documentDrop) self->documentDrop->revoke();
                if (!self->key.empty()) RemovePropW(hwnd, self->key.c_str());
                break;
            case WM_NCDESTROY:
                SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
                self->window = nullptr;
                self->closing = true;
                SetEvent(self->changed);
                break;
            }
        } catch (...) {
            self->windowError = std::current_exception();
            self->closing = true;
            SetEvent(self->changed);
            return 0;
        }
        return DefWindowProcW(hwnd, message, w, l);
    }

    void updateIcons(UINT dpi) {
        if (iconPath.empty()) return;
        WIN32_FILE_ATTRIBUTE_DATA file{};
        if (!GetFileAttributesExW(iconPath.c_str(), GetFileExInfoStandard, &file) ||
            (file.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) ||
            file.nFileSizeHigh || !file.nFileSizeLow || file.nFileSizeLow > (1u << 20)) return;
        auto apply = [&](HICON& current, WPARAM kind, int metric) {
            int size = GetSystemMetricsForDpi(metric, dpi);
            auto icon = static_cast<HICON>(LoadImageW(nullptr, iconPath.c_str(), IMAGE_ICON,
                                                      size, size, LR_LOADFROMFILE));
            if (!icon) return;
            SendMessageW(outerWindow(), WM_SETICON, kind, reinterpret_cast<LPARAM>(icon));
            if (current) DestroyIcon(current);
            current = icon;
        };
        apply(largeIcon, ICON_BIG, SM_CXICON);
        apply(smallIcon, ICON_SMALL, SM_CXSMICON);
    }

    void enableFileDrop(const std::filesystem::path& home) {
        documentDrop.emplace();
        std::unique_ptr<DocumentDropTarget, decltype([](DocumentDropTarget* target) { target->Release(); })>
            target(new DocumentDropTarget([this, home](const auto& files) {
                if (closing) return false;
                auto target = window;
                auto origin = GetForegroundWindow();
                auto generation = focusSession.load();
                auto current = [this, target, origin, generation] {
                    auto foreground = GetForegroundWindow();
                    return target && origin && !closing && !finished && focusSession == generation &&
                        (foreground == origin || foreground == GetAncestor(target, GA_ROOT)) &&
                        IsWindowVisible(target) && IsWindowEnabled(target) && !IsIconic(GetAncestor(target, GA_ROOT));
                };
                auto imported = importDocuments(home, files, [this] { return closing.load(); },
                                                false, DocumentInbox::Documents);
                bool copied = !imported.empty();
                if (copied && usesUIKit && current())
                    pointers.pushDocumentDrop([current, paths = std::move(imported)]() mutable {
                        return current() ? std::exchange(paths, {}) : std::vector<std::string>{};
                    });
                if (window && !closing) {
                    auto caption = title + (copied ? L" — Files copied to Documents/Inbox" :
                                            L" — File drop failed");
                    SetWindowTextW(window, caption.c_str());
                    SetTimer(window, 4, 5000, nullptr);
                }
                return copied;
            }));
        auto result = documentDrop->attach(window, target.get());
        if (FAILED(result)) {
            documentDrop.reset();
            if (trace) std::fprintf(stderr, "desktop file drop unavailable: %#lx\n", static_cast<unsigned long>(result));
        }
    }

    // The guest may rotate after launch. Ignore square intermediates and
    // transient snapshots. Keep user sizing until the orientation changes.
    void followOrientation(const Frame& frame) {
        if (!autoOrient || !frame.width || !frame.height) return;
        const bool wide = frame.width > frame.height;
        if (frame.width == frame.height || wide == landscape || IsZoomed(outerWindow()) || IsIconic(outerWindow())) {
            rotatedFrames = 0;
            return;
        }
        if (++rotatedFrames < 2) return;
        rotatedFrames = 0;
        RECT client{}, outer{};
        MONITORINFO monitor{};
        monitor.cbSize = sizeof monitor;
        if (!GetClientRect(window, &client) || !GetWindowRect(outerWindow(), &outer) ||
            !GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &monitor)) return;
        // A manually resized window may already have the desired orientation.
        if ((client.right > client.bottom) == wide && client.right != client.bottom) {
            landscape = wide;
            return;
        }
        const auto work = monitor.rcWork;
        const LONG dx = outer.right - outer.left - client.right;
        const LONG dy = outer.bottom - outer.top - client.bottom;
        const double scale = std::min({double(std::max(client.right, client.bottom)) / std::max(frame.width, frame.height),
            double(work.right - work.left - dx) / frame.width, double(work.bottom - work.top - dy) / frame.height});
        if (scale <= 0) return;
        const LONG w = std::lround(frame.width * scale) + dx, h = std::lround(frame.height * scale) + dy;
        const LONG x = std::clamp((outer.left + outer.right - w) / 2, work.left, work.right - w);
        const LONG y = std::clamp((outer.top + outer.bottom - h) / 2, work.top, work.bottom - h);
        if (SetWindowPos(outerWindow(), nullptr, x, y, w, h, SWP_NOACTIVATE | SWP_NOZORDER)) landscape = wide;
    }

    void create(std::wstring_view appTitle, Display& display, const std::filesystem::path& documentHome,
                bool pixelPanel) {
        title = appTitle;
        previousDpi = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        if (!previousDpi) winError("set desktop DPI awareness");
        changed = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!changed) winError("create desktop event");
        WNDCLASSW wc{};
        wc.lpfnWndProc = procedure;
        wc.hInstance = instance;
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        wc.lpszClassName = className;
        registration = RegisterClassW(&wc);
        if (!registration) winError("register desktop window");
        auto dpi = GetDpiForSystem();
        auto scale = double(dpi) / USER_DEFAULT_SCREEN_DPI;
        if (!display.available()) display = {390, 844, float(scale)};
        RECT work{}, border{};
        constexpr DWORD style = WS_OVERLAPPEDWINDOW;
        if (!SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0) ||
            !AdjustWindowRectExForDpi(&border, style, FALSE, 0, dpi)) winError("size desktop window");
        auto dx = border.right - border.left, dy = border.bottom - border.top;
        int width = work.right - work.left, height = work.bottom - work.top;
        const double fit = std::min((width - dx) / double(display.width), (height - dy) / double(display.height));
        scale = std::min(scale, fit);
        if (!(scale > 0)) throw std::runtime_error("desktop work area is too small");
        int w = int(std::lround(display.width * scale) + dx);
        int h = int(std::lround(display.height * scale) + dy);
        // Some full-screen renderers choose their drawable from the panel
        // bounds even when UIKit advertises a higher backing scale. Size the
        // virtual panel in pixels independently of the initial window. Keep
        // its aspect ratio and cap the backing size at the phone's 3x mode.
        auto parent = host.open(boot != nullptr, int(std::lround(display.width)), int(std::lround(display.height)));
        // The WinUI frame owns the desktop composition tree. A bitmap
        // painted straight into the child DC can end up behind the XAML
        // content. Give the child a composition target, including UIKit
        // frames emitted before the first Metal drawable.
        if (parent) composition.enabled = true;
        if (pixelPanel) {
            const double backing = std::clamp(fit, 1., 3.);
            display = {float(std::round(display.width * backing)),
                       float(std::round(display.height * backing)), 1};
        }
        int x = work.left + (width - w) / 2, y = work.top + (height - h) / 2;
        if (parent) {
            RECT bounds{};
            GetClientRect(parent, &bounds);
            x = 0;
            y = int(INT_PTR(GetPropW(parent, mirror::marker)));
            w = bounds.right;
            h = bounds.bottom - y;
        }
        if (!CreateWindowExW(0, className, title.c_str(), parent ? WS_CHILD | WS_CLIPSIBLINGS : style,
                x, y, w, h, parent, nullptr, instance, this)) winError("create desktop window");
        if (!key.empty() && !SetPropW(window, key.c_str(), reinterpret_cast<HANDLE>(1)))
            winError("register application window");
        updateIcons(GetDpiForWindow(window));
        if (!documentHome.empty()) enableFileDrop(documentHome);
        SetTimer(window, 1, 50, nullptr);
        ShowWindow(window, SW_SHOW);
        UpdateWindow(window);
    }

    static bool isBlankFrame(const Frame& frame) {
        const auto& px = frame.bgra;
        for (size_t i = 0; i + 3 < px.size(); i += 4)
            if (px[i] | px[i + 1] | px[i + 2]) return false;
        return !px.empty();
    }

    void submit(Frame frame) {
        uint64_t pixels = uint64_t(frame.width) * frame.height;
        if (!pixels || !frame.layers || frame.layers > IUWP_MAX_LAYERS ||
            pixels > UINT32_MAX / 4 / frame.layers ||
            ((frame.gpuTicket && !frame.sharedTexture) ||
             (frame.sharedTexture ? (frame.layers != 1 || !frame.bgra.empty() || !frame.adapterLuid ||
                                     frame.gpuTicket || frame.list.top || frame.list.bottom ||
                                     frame.list.up || frame.list.down || !frame.listTexture.empty() ||
                                     !frame.edges.empty() || frame.retainedFrame || frame.retainedBase ||
                                     frame.retainedStamp || frame.retainedBaseStamp || frame.changedLayers ||
                                     frame.recoveredRows)
                                  : frame.bgra.size() != pixels * 4 * frame.layers)))
            throw std::runtime_error("invalid desktop frame");
        prepareListTexture(frame, layerServer, trace);
        {
            std::unique_lock lock(mutex);
            // Initial swapchain setup can span several guest frames. Preserve
            // the one diagnostic GPU capture until the HWND thread takes it.
            // Ordinary presents still coalesce. Never block shutdown indefinitely.
            if (boot && pending.capturedVariedRGB)
                captureTaken.wait_for(lock, std::chrono::seconds(2), [this] {
                    return closing.load() || !pending.capturedVariedRGB;
                });
            std::swap(pending, frame);
            pendingWheels = polledWheels;
            pendingDrag = polledDrag;
            pendingFocus = focusSession.load();
        }
        SetEvent(changed);
    }

    int run(Mounts paths, std::function<int(const Mounts&)> guest) {
        paths.present = [this](Frame frame) { submit(std::move(frame)); };
        paths.pollPointer = [this] {
            if (boot && closing) return std::optional<IuwpPointer>{};
            auto point = boot ? boot->poll(pointers) : pointers.poll();
            if (point && !boot) polledDrag.consume(*point);
            return point;
        };
        paths.inputWaiting = [this](bool wheelOnly) {
            return wheelOnly ? pointers.wheelWaiting() : !pointers.empty();
        };
        paths.pollInput = [this] {
            auto input = pointers.pollInput();
            if (input && input->key == IUWP_KEY_WHEEL) ++polledWheels;
            if (input && !input->key) {
                polledDrag.consume(input->pointer);
                if (asyncList && input->pointer.phase == IUWP_POINTER_MOVE)
                    input->composedListFrame = composedPan.frameFor(polledDrag.press);
            }
            return input;
        };
        if (!paths.home.empty() && !paths.runtime.empty()) {
            paths.pickDocument = [this, home = paths.home]
                                 (std::optional<PickFilter> filter) -> std::vector<std::string> {
                if (!filter) return {};
                std::unique_lock lock(mutex);
                if (closing || request) return {};
                request = PickerRequest{std::string(filter->types), filter->multiple && !filter->photo};
                SetEvent(changed);
                picked.wait(lock, [this] { return closing || !request; });
                if (closing) return {};
                auto files = std::exchange(selected, {});
                lock.unlock();
                return stageDocuments(home, files, *filter, [this] { return closing.load(); });
            };
        }
        frameTiming = std::find(paths.environment.begin(), paths.environment.end(), "IUWP_FRAME_TIMING=1")
                      != paths.environment.end();
        asyncList = layerServer || (composition.enabled && std::find(paths.environment.begin(), paths.environment.end(),
            "IUWP_ASYNC_LIST=1") != paths.environment.end());
        usesUIKit = !paths.runtime.empty();
        localPasteboard = usesUIKit && (paths.localPasteboard || paths.isolatedPasteboard);
        if (usesUIKit) paths.visibility = &scene;
        if (usesUIKit && !boot && !paths.systemMode()) {
            inputWake.event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
            if (inputWake.event) {
                paths.inputWake = &inputWake;
                pointers.wakeOnInput([this] {
                    if (!inputWake.pending.exchange(true)) SetEvent(inputWake.event);
                });
            }
        }
        paths.cancelled = [this] { return closing && GetTickCount64() >= closeDeadline; };
        if (boot) paths.bootMinimized = [this] { return bootMinimized.load(); };
        paths.interactive = true;
        worker = std::thread([this, paths = std::move(paths), guest = std::move(guest)] {
            try { status = guest(paths); }
            catch (...) { guestError = std::current_exception(); }
            finished = true;
            SetEvent(changed);
        });
        while (!closing) {
            HANDLE events[] = {changed, wheelTimer};
            DWORD count = wheelArmed ? 2 : 1;
            auto result = MsgWaitForMultipleObjectsEx(count, events, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
            if (result == WAIT_FAILED) winError("wait for desktop events");
            if (closing) break; // A synchronous close may have destroyed the HWND during the wait.
            if (count == 2 && result == WAIT_OBJECT_0 + 1 && wheelArmed) {
                wheelArmed = false;
                advanceWheel();
                UpdateWindow(window);
            }
            if (result == WAIT_OBJECT_0) {
                // Read completion before taking the frame. A guest finishing
                // later will wake us again, even if its last frame was taken.
                bool done = finished.load();
                Frame next{};
                uint64_t wheels;
                uint64_t focus;
                DragSample drag;
                std::optional<PickerRequest> picker;
                {
                    std::lock_guard lock(mutex);
                    std::swap(next, pending);
                    wheels = pendingWheels;
                    focus = pendingFocus;
                    drag = pendingDrag;
                    picker = request;
                }
                if (next.capturedVariedRGB) captureTaken.notify_one();
                if (next.renderReady.valid() &&
                    !(next.signalQueued.valid() && next.signalQueued.get()) &&
                    !next.renderReady.get()) next = {};
                if (!next.empty() &&
                    !(!next.sharedTexture && image.metalDrawable && !next.metalDrawable && isBlankFrame(next))) {
                    composedPan.reset();
                    if (image.empty()) KillTimer(window, 1);
                    // UIKit can send smaller animation frames. Pointer positions
                    // are normalized to the viewport, which only changes shape
                    // when the aspect ratio changes.
                    if (boot && (image.boot.epoch != next.boot.epoch ||
                                 (!next.boot.epoch && image.boot.sequence != next.boot.sequence))) {
                        paintedBoot = {};
                        boot->cancelButton();
                        cancelContact();
                    } else if (uint64_t(next.width) * image.height != uint64_t(next.height) * image.width)
                        cancelContact();
                    followOrientation(next);
                    bool held = continueDrag(next, drag);
                    if (held || (wheelMotion && wheels != shownWheels)) next.recoverListRows(image);
                    if (!held && !keepWheelPreview(next, wheels)) endPreview();
                    shownWheels = wheels;
                    compositor.replace(image, next);
                    composition.replace(image, next);
                    image = std::move(next);
                    hud.pending = hud.popup != nullptr;
                    if (focusSession != focus || GetFocus() != window || GetForegroundWindow() != outerWindow())
                        image.imeCaret.reset();
                    if (image.imeCaret || imePlacement) placeIme();
                    if (held) preview(IUWP_POINTER_MOVE, latestPoint);
                    InvalidateRect(window, nullptr, FALSE);
                    UpdateWindow(window);
                }
                if (picker) {
                    std::vector<std::filesystem::path> choice;
                    if (!closing && GetForegroundWindow() == outerWindow()) {
                        cancelContact();
                        choice = DocumentDialog{}.show(outerWindow(), picker->types, picker->multiple);
                    }
                    {
                        std::lock_guard lock(mutex);
                        selected = std::move(choice);
                        request.reset();
                    }
                    picked.notify_one();
                }
                if (done) {
                    cancelContact();
                    if (guestError || status || image.empty()) break;
                }
            }
            MSG msg;
            while (!closing && PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                if (msg.message == WM_QUIT) { closing = true; break; }
                if (!boot) TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
        }
        stopWorker();
        if (windowError) std::rethrow_exception(windowError);
        if (guestError) std::rethrow_exception(guestError);
        return status;
    }
};
} // namespace

bool activateDesktop(const wchar_t* home) {
    LARGE_INTEGER entry{};
    QueryPerformanceCounter(&entry);
    auto key = windowKey(home);
    HWND window = nullptr;
    HWND root{};
    while ((root = FindWindowExW(nullptr, root, nullptr, nullptr))) {
        window = GetPropW(root, mirror::marker) ? FindWindowExW(root, nullptr, Desktop::className, nullptr) : root;
        wchar_t name[64]{};
        if (!window || !GetClassNameW(window, name, 64) || wcscmp(name, Desktop::className)) continue;
        if (!GetPropW(window, key.c_str())) continue;
        // Class names and window properties alone do not prove ownership.
        DWORD pid = 0;
        GetWindowThreadProcessId(window, &pid);
        HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (!process) continue;
        wchar_t ours[32768], theirs[32768];
        DWORD count = 32768;
        bool queried = QueryFullProcessImageNameW(process, 0, theirs, &count);
        CloseHandle(process);
        std::error_code error;
        DWORD length = GetModuleFileNameW(nullptr, ours, 32768);
        if (!queried || !length || length >= 32768 ||
            !std::filesystem::equivalent(ours, theirs, error)) continue;
        LARGE_INTEGER begin{}, end{};
        window = root;
        if (IsIconic(window)) {
            QueryPerformanceCounter(&begin);
            ShowWindowAsync(window, SW_RESTORE);
            QueryPerformanceCounter(&end);
        }
        auto popup = GetLastActivePopup(window);
        SetForegroundWindow(popup && IsWindowVisible(popup) ? popup : window);
        std::fputs("iUWP window reused\n", stderr);
        if (entry.QuadPart) std::fprintf(stderr, "iUWP activation-qpc=%lld\n", entry.QuadPart);
        if (begin.QuadPart && end.QuadPart)
            std::fprintf(stderr, "iUWP restore-qpc=%lld,%lld\n", begin.QuadPart, end.QuadPart);
        return true;
    }
    return false;
}

int runDesktop(std::wstring_view title, Mounts paths, std::function<int(const Mounts&)> runGuest,
               bool trace, DesktopLaunch launch, BootPointerGate* boot) {
    Desktop desktop;
    desktop.boot = boot;
    if (launch != DesktopLaunch::direct) {
        desktop.key = windowKey(paths.home.c_str());
        // Serialize concurrent first opens and wait for a closing process
        // to finish writing preferences before another guest can start.
        HANDLE owner = CreateMutexW(nullptr, FALSE, (L"Local\\" + desktop.key).c_str());
        if (!owner) winError("create application window mutex");
        auto until = GetTickCount64() + SceneVisibility::closeTimeoutMs + 2000;
        for (;;) {
            DWORD result = WaitForSingleObject(owner, launch == DesktopLaunch::exclusive ? 0 : 50);
            if (result == WAIT_OBJECT_0 || result == WAIT_ABANDONED) {
                desktop.owner = owner;
                break;
            }
            if (result == WAIT_TIMEOUT && launch == DesktopLaunch::exclusive) {
                CloseHandle(owner);
                throw std::runtime_error("close the existing application window before starting a shared session");
            }
            if (result != WAIT_TIMEOUT || GetTickCount64() >= until) {
                CloseHandle(owner);
                throw std::runtime_error("application window is busy on another desktop or closing");
            }
            if (activateDesktop(paths.home.c_str())) {
                CloseHandle(owner);
                return 0;
            }
        }
    }
    if (launch != DesktopLaunch::direct) {
        setTaskbarIdentity(desktop.key, trace);
    } else if (!paths.home.empty() && !paths.bundleIdentifier.empty()) {
        // Do not opt a direct launch into the single-window protocol.
        try { setTaskbarIdentity(windowKey(paths.home.c_str()), trace); }
        catch (const std::system_error&) { /* Optional on filesystems without file IDs. */ }
    }
    // Only use the installer's re-encoded icon beside the versioned bundle.
    if (!paths.installation.empty()) desktop.iconPath = paths.installation / L"shell.ico";
    desktop.trace = trace;
    desktop.layerServer = std::find(paths.environment.begin(), paths.environment.end(),
        "IUWP_LAYER_SERVER=1") != paths.environment.end();
    desktop.composition.enabled = boot || desktop.layerServer || std::find(paths.environment.begin(), paths.environment.end(),
        "IUWP_DIRECT_COMPOSITION=1") != paths.environment.end();
    desktop.autoOrient = paths.autoOrient;
    desktop.landscape = paths.display.width > paths.display.height;
    const bool pixelPanel = desktop.autoOrient && desktop.landscape && !paths.runtime.empty() &&
        std::filesystem::is_regular_file(paths.runtime / "iUWPGPU.bundle" / "iUWPGPU");
    desktop.create(title, paths.display, paths.runtime.empty() ? std::filesystem::path{} : paths.home, pixelPanel);
    // UIKit exposes the device's native portrait coordinate space even when
    // its scene starts landscape. The scene owns the drawable rotation.
    if (paths.autoOrient && desktop.landscape)
        std::swap(paths.display.width, paths.display.height);
    return desktop.run(std::move(paths), std::move(runGuest));
}
} // namespace iuwp
