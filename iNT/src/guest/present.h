// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdint.h>
#include "../../third_party/ioswine/layer_scene.h"

#define IUWP_DISPLAY_SERVICE "org.iuwp.display"
#define IUWP_PRESENT_FRAME 1u
#define IUWP_POLL_POINTER 2u
#define IUWP_POLL_INPUT 3u
#define IUWP_COPY_TEXT 4u
#define IUWP_PASTE_TEXT 5u
#define IUWP_PICK_DOCUMENT 6u
#define IUWP_DECLINE_DOCUMENT 7u
#define IUWP_POLL_BACKGROUND 8u
#define IUWP_PICK_PHOTO 9u
#define IUWP_PICK_DOCUMENTS 10u
#define IUWP_PRESENT_LAYERS 11u
#define IUWP_PRESENT_LIST 12u
#define IUWP_PRESENT_LIST_EDGES 13u
#define IUWP_INPUT_WAITING 14u
#define IUWP_WHEEL_WAITING 15u
#define IUWP_PRESENT_RETAINED 16u
#define IUWP_STAGE_IME_CARET 17u
#define IUWP_TAKE_DOCUMENT_DROP 18u
#define IUWP_PRESENT_SUBTREE 19u
#define IUWP_AUDIO_OUTPUT 20u
#define IUWP_AUDIO_MAX_FRAMES 4096u
#define IUWP_GPU_CLEAR 21u
#define IUWP_GPU_COMMAND 22u
#define IUWP_PRESENT_METAL 23u
#define IUWP_PRESENT_METAL_RESIDENT 24u
#define IUWP_WATCH_INPUT 25u
#define IUWP_INPUT_READY 26u
#define IUWP_GPU_LIBRARY_LIMIT (16u * 1024u * 1024u)
// IuwpDrawResident.b reserves bit 31 for intermediate encoders. With
// target zero and no payload this flag finishes outstanding resident work.
#define IUWP_GPU_CONTINUE_PASS (1u << 31)
// IuwpSurfaceAttachment.b selects a view of the same BGRA8 bytes.
// Zero preserves the original linear view and wire layout.
#define IUWP_GPU_SURFACE_SRGB 81u
enum { IuwpLibrary = 1, IuwpFunction, IuwpPipeline, IuwpDraw, IuwpRelease,
       IuwpAttachment, IuwpReadAspect, IuwpWriteAspect, IuwpSampleTexture, IuwpStageBuffer,
       IuwpFragmentTextures, IuwpDrawResident, IuwpSurfaceAttachment,
       IuwpDrawQueued, IuwpDrawStatus, IuwpDrawRetire, IuwpDispatch };
// Pipeline creation with b=0 and no descriptor bytes takes a kernel in a.
// Pipeline queries with nonzero b return value+1 (zero means failure).
enum { IuwpPipelineInfo = IuwpFragmentTextures, IuwpMaxThreads = 1,
       IuwpExecutionWidth, IuwpStaticThreadgroupBytes, IuwpComputeBuffers,
       IuwpComputeBufferWrites, IuwpComputeTextures, IuwpComputeTextureWrites };
// Dispatch a=state, b=0 threads or 1 groups. Six grid/group dimensions
// precede the bindings. The shared pixel arena holds their bytes in order.
enum { IuwpComputeBuffer = 1, IuwpComputeTexture, IuwpComputeMemory };
// Buffers use width as the byte offset. For aliases, format holds the
// original slot plus one and length is zero (no duplicate payload).
typedef struct { uint32_t kind, index, length, format, width, height; } IuwpComputeBinding;
typedef struct {
    uint64_t data, pixels;
    uint32_t op, a, b, length, width, height;
} IuwpGpuRequest;
uint32_t iuwp_gpu_command(IuwpGpuRequest request);
#define IUWP_GPU_MAX_DIMENSION 16384u
#define IUWP_GPU_MAX_BYTES (64u * 1024u * 1024u)
typedef struct { double red, green, blue, alpha; } IuwpClearColor;
#define IUWP_DEFER_INPUT (-2)
#define IUWP_IDLE_UNCHANGED (-3)
// Full-width list viewport [top,bottom) and available pixel travel.
typedef struct { uint32_t top, bottom, up, down; } IuwpList;
// Optional BGRA rows immediately above and below the visible list, packed
// in that order. Both endpoints derive the same sizes from validated bounds.
static inline uint32_t iuwp_edge_rows(IuwpList list, uint32_t height, int above) {
    uint32_t limit = (list.bottom - list.top) / 12;
    uint32_t available = above ? list.top : height - list.bottom;
    uint32_t travel = above ? list.down : list.up;
    if (available < limit) limit = available;
    return travel < limit ? travel : limit;
}
#define IUWP_MAX_LAYERS 64u
#define IUWP_BGRA_PREMULTIPLIED 1u

// A complete paint list of retained, full-viewport UIWindow textures.
// Offset i in BGRA supplies texture i+1 when its changed bit is set. The
// acknowledged base must still be current before a texture may be reused.
typedef struct {
    IWLayerScene scene;
    uint32_t base;
    uint64_t changed;
    IWLayerDraw draws[IUWP_MAX_LAYERS];
} IuwpRetainedScene;

#define IUWP_POINTER_DOWN 1u
#define IUWP_POINTER_MOVE 2u
#define IUWP_POINTER_UP 3u
#define IUWP_POINTER_CANCEL 4u
// Keep the initial pair and the latest pair from each burst of moves.
#define IUWP_MOVE_HISTORY 4u

// Coordinates are fractions of the displayed image, with (0,0) at top left.
// time_ns uses the same monotonic epoch as the guest Mach clock.
typedef struct {
    uint32_t phase, id;
    float x, y;
    uint64_t time_ns;
} IuwpPointer;

#define IUWP_KEY_TEXT 1u
#define IUWP_KEY_DELETE 2u
#define IUWP_KEY_RETURN 3u
#define IUWP_KEY_ESCAPE 4u
#define IUWP_KEY_SELECT_ALL 5u
#define IUWP_KEY_COPY 6u
#define IUWP_KEY_CUT 7u
#define IUWP_KEY_PASTE 8u
// Explicit transfers between UIPasteboard.generalPasteboard and the desktop.
// Unlike editing keys these do not require or modify a first responder.
#define IUWP_KEY_EXPORT_BOARD 9u
#define IUWP_KEY_IMPORT_BOARD 10u
// Wheel events use pointer.x/y for the cursor and a signed fraction of
// the viewport height for the content offset. Positive scrolls down.
#define IUWP_KEY_WHEEL 11u
#define IUWP_KEY_LEFT 12u
#define IUWP_KEY_RIGHT 13u
#define IUWP_KEY_HOME 14u
#define IUWP_KEY_END 15u
#define IUWP_KEY_SELECT_LEFT 16u
#define IUWP_KEY_SELECT_RIGHT 17u
#define IUWP_KEY_SELECT_HOME 18u
#define IUWP_KEY_SELECT_END 19u
#define IUWP_KEY_FORWARD_DELETE 20u
#define IUWP_INPUT_DOCUMENT_DROP 21u

#define IUWP_CLIPBOARD_UNITS 16384u
#define IUWP_DOCUMENT_PATH 1024u
#define IUWP_DOCUMENT_COUNT 16u
#define IUWP_DOCUMENT_TYPES 512u
#define IUWP_PHOTO_TYPES "png;jpg;jpeg"
#define IUWP_PHOTO_MAX_BYTES (64u * 1024u * 1024u)

// Exactly one of pointer.phase and key is nonzero for a queued event.
// A text event contains length UTF-16 code units, without a terminator.
typedef struct IuwpInput {
    IuwpPointer pointer;
    uint32_t key, length;
    union {
#ifdef __cplusplus
        // The host transmits all 160 bytes, including unused text storage.
        uint16_t text[64]{};
#else
        uint16_t text[64];
#endif
        float wheel;
        // MOVE only. Last retained scene being previewed by DirectComposition
        // for this press. Zero asks UIKit to render normally. No new wire bytes.
        uint32_t composedListFrame;
    };
} IuwpInput;

#ifdef __cplusplus
extern "C" {
#endif

// Submit premultiplied BGRA8 pixels synchronously. Stride is in bytes.
// Keep the buffer readable and unchanged until this call returns. Zero means success.
int iuwp_submit_frame(const void *bgra, unsigned width, unsigned height, unsigned stride);
int iuwp_submit_metal(const void *bgra, unsigned width, unsigned height, unsigned stride);
int iuwp_submit_metal_resident(uint32_t handle, uint32_t width, uint32_t height);
// Interleaved float stereo. Return accepted frames, free frames for a query
// (NULL, 0, rate), or -1 on error. Release the stream with (NULL, 0, 0).
int iuwp_audio_output(const float *stereo, uint32_t frames, uint32_t rate);
int iuwp_gpu_connect(uint32_t accelerator);
// Synchronous render pass and tightly packed BGRA8Unorm readback.
int iuwp_gpu_clear(void *bgra, uint32_t width, uint32_t height, IuwpClearColor color);
// Consecutive screen-sized, tightly packed textures, back to front.
int iuwp_submit_retained(const void *bgra, IuwpList list, const void *edges,
                         const IuwpRetainedScene *scene);
// The texture is tight BGRA, ordered as rows above, viewport, rows below.
int iuwp_submit_subtree(const void *bgra, IuwpList list, const void *texture,
                        const IuwpRetainedScene *scene);
int iuwp_submit_layers(const void *bgra, unsigned width, unsigned height, unsigned count);

int iuwp_submit_list(const void *bgra, unsigned width, unsigned height, unsigned count, IuwpList list);

int iuwp_submit_list_edges(const void *bgra, unsigned width, unsigned height, unsigned count,
                           IuwpList list, const void *edges);

// Normalized bounds within the display image. Consumed by the next submission.
typedef struct { float left, top, right, bottom; } IuwpImeCaret;
int iuwp_stage_ime_caret(IuwpImeCaret caret);

// Nonblocking. Returns 1 for an event, 0 for an empty queue, -1 on error.
int iuwp_poll_pointer(IuwpPointer *event);
int iuwp_poll_input(IuwpInput *event);
int iuwp_watch_input(uint32_t port);
// Same status without dequeuing an event or transferring any input data.
int iuwp_input_waiting(void);
int iuwp_wheel_waiting(void);
// Called on the main loop after UIKit enters the background. Returns 1
// for window close, 0 while minimized, and -1 on a transport error.
int iuwp_poll_background(void);

// One transfer per desktop shortcut. Counts are UTF-16 units without a NUL.
// Copy returns zero on success. Paste returns the number of units or -1.
int iuwp_copy_text(const uint16_t *text, uint32_t length);
int iuwp_paste_text(uint16_t *text, uint32_t capacity);

// Use an IUWP_DOCUMENT_PATH byte buffer. Semicolon-separated extensions
// or "" for any file. Return the UTF-8 guest
// path length excluding NUL, 0 for cancellation and -1 for a protocol error.
int iuwp_pick_document(const char *extensions, char *path, uint32_t capacity);
// A separate request keeps the single-file ABI intact. The reply counts
// occupied slots, each holding a NUL-terminated UTF-8 path in shell order.
typedef struct { char paths[IUWP_DOCUMENT_COUNT][IUWP_DOCUMENT_PATH]; } IuwpDocuments;
int iuwp_pick_documents(const char *extensions, IuwpDocuments *documents);
// Consume the paths committed by the OLE drop associated with the current input.
int iuwp_take_document_drop(IuwpDocuments *documents);
// Same return values. The host checks photo size and signature before import.
int iuwp_pick_photo(char *path, uint32_t capacity);
// Complete an unsupported picker request without consuming a host file.
void iuwp_decline_document(void);

#ifdef __cplusplus
}
#endif
