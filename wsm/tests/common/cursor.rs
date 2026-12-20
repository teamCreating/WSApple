//! Time client mouse messages through the guest's IOMobileFramebuffer swaps.
//! A native cursor change or a write to EvGlobals cannot complete a sample.

use crate::win_input::Window;
use std::time::{Duration, Instant};
use wsm::ipc::Client;
use wsm::surface::{CursorPresentation, Presentation};

// Keep the whole cursor layer inside the display and avoid the login controls.
// Move in both directions on each axis. No point repeats during the probe.
const PATH: [(f64, f64); 6] = [
    (0.40, 0.26),
    (0.68, 0.26),
    (0.82, 0.45),
    (0.68, 0.66),
    (0.40, 0.66),
    (0.18, 0.46),
];

// Client coordinates and guest coordinates are rounded independently.
const TOLERANCE: u32 = 8;

fn pixel((x, y): (f64, f64), frame: &Presentation) -> [i32; 2] {
    let project = |f: f64, size: u32| (f * f64::from(size - 1)).round() as i32;
    [project(x, frame.width), project(y, frame.height)]
}

fn visible(layer: CursorPresentation, frame: &Presentation) -> Option<[i32; 4]> {
    let [x, y, w, h] = layer.destination?;
    (layer.producer_pid == frame.producer_pid
        && layer.surface != 0
        && (1..=256).contains(&w)
        && (1..=256).contains(&h)
        && x >= 0
        && y >= 0
        && x.saturating_add(w) <= frame.width as i32
        && y.saturating_add(h) <= frame.height as i32)
        .then_some([x, y, w, h])
}

// The destination is the layer origin. The pointer hotspot can be inset.
// Use the warmup's hotspot and size for all six subsequent measurements.
fn offsets(layer: CursorPresentation, frame: &Presentation, target: [i32; 2]) -> Option<[i32; 4]> {
    let [x, y, w, h] = visible(layer, frame)?;
    let dx = target[0] - x;
    let dy = target[1] - y;
    let pad = TOLERANCE as i32;
    ((-pad..w + pad).contains(&dx) && (-pad..h + pad).contains(&dy)).then_some([dx, dy, w, h])
}

fn matches(
    layer: CursorPresentation,
    frame: &Presentation,
    after: u64,
    target: [i32; 2],
    reference: Option<[i32; 4]>,
) -> bool {
    if layer.serial <= after {
        return false;
    }
    let Some([dx, dy, w, h]) = offsets(layer, frame, target) else {
        return false;
    };
    reference.is_none_or(|[rx, ry, rw, rh]| {
        (w, h) == (rw, rh) && dx.abs_diff(rx) <= TOLERANCE && dy.abs_diff(ry) <= TOLERANCE
    })
}

/// Run once on a stable login screen, before typing. Durations include the
/// Win32 post, guest processing, cursor submission, IPC and observer polling.
/// The timeout bounds a missing response. It is not a latency target.
pub fn measure(window: &Window, ipc: &mut Client, frame: &Presentation) -> [Duration; 6] {
    assert!(frame.width > 0 && frame.height > 0);
    let mut origin = (0.18, 0.26);
    let initial = ipc.last_cursor_presentation().unwrap();
    if initial.is_some_and(|p| offsets(p, frame, pixel(origin, frame)).is_some()) {
        origin = (0.18, 0.62);
    }

    let epoch = Instant::now();
    let mut reference = None;
    let mut samples = [Duration::ZERO; 6];
    for (step, point) in std::iter::once(origin).chain(PATH).enumerate() {
        let target = pixel(point, frame);
        let previous = ipc.last_cursor_presentation().unwrap();
        let after = previous.map_or(0, |p| p.serial);
        assert!(
            !previous.is_some_and(|p| matches(p, frame, 0, target, reference)),
            "cursor already at probe target {target:?}"
        );
        let sent = Instant::now();
        window.move_to(point.0, point.1);
        loop {
            let latest = ipc.last_cursor_presentation().unwrap();
            let now = Instant::now();
            let latency = now.duration_since(sent);
            assert!(
                latency < Duration::from_secs(10),
                "no matching WindowServer cursor at {target:?} after serial {after}, last {latest:?}"
            );
            if let Some(layer) = latest
                && matches(layer, frame, after, target, reference)
            {
                eprintln!(
                    "cursor step {step} sent={:?} target={target:?} seen={:?} layer={layer:?} delay={latency:?}",
                    sent.duration_since(epoch),
                    now.duration_since(epoch)
                );
                if step == 0 {
                    reference = offsets(layer, frame, target);
                } else {
                    samples[step - 1] = latency;
                }
                break;
            }
            std::thread::sleep(Duration::from_millis(4));
        }
    }
    let mut ordered = samples;
    ordered.sort_unstable();
    let median = (ordered[2] + ordered[3]) / 2;
    eprintln!(
        "WindowServer cursor observed delays {samples:?}, median={median:?} max={:?}",
        ordered[5]
    );
    samples
}

#[test]
fn cursor_delay_needs_new_matching_guest_geometry() {
    let frame = crate::desktop(1, 1, true);
    let target = pixel((0.5, 0.25), &frame);
    assert_eq!(target, [960, 270]);
    let layer = CursorPresentation {
        serial: 5,
        producer_pid: frame.producer_pid,
        surface: 8,
        destination: Some([953, 262, 128, 128]),
    };
    let reference = Some([7, 8, 128, 128]);
    let hit = |p| matches(p, &frame, 4, target, reference);
    assert_eq!(offsets(layer, &frame, target), reference);
    assert!(hit(layer));
    assert!(!hit(CursorPresentation { serial: 4, ..layer }));
    assert!(!hit(CursorPresentation {
        surface: 0,
        ..layer
    }));
    assert!(!hit(CursorPresentation {
        producer_pid: frame.producer_pid + 1,
        ..layer
    }));
    for destination in [
        None,
        Some([953, 262, 64, 64]),
        Some([953, 250, 128, 128]),
        Some([940, 262, 128, 128]),
        Some([1920, 262, 128, 128]),
    ] {
        assert!(!hit(CursorPresentation {
            destination,
            ..layer
        }));
    }
}
