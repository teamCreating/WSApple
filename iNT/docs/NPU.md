# NPU inference for iNT applications

## Automatic Core ML acceleration

On Windows x64, build the optional OpenVINO plug-in and the iOS bridge once. Launch an existing IPA normally with the default iNT host and a prepared application sysroot. The application binary and its bundled models stay unchanged. Run the commands from the workspace root in PowerShell 7.

```powershell
./build.ps1 -Npu
./wsapple.ps1 ipa open --sysroot $sysroot --trace-services $ipa
```

The same automatic selection applies to `ipa run`. A new process is required after rebuilding or changing settings. In service traces, `NPU device=NPU.0 name=Intel(R) AI Boost` reports a successful compilation. Each `coreml-npu prediction slot=…` records a completed inference. Slot numbers are local to the launch. Set `$env:IUWP_COREML_NPU = '0'` before launch to disable automatic conversion and remove that variable to restore it.

The bridge handles [MLModel](https://developer.apple.com/documentation/coreml/mlmodel) URL factories, asynchronous URL loading, synchronous and asynchronous predictions and batches. It honors the default all-devices policy and [CPU plus Neural Engine](https://developer.apple.com/documentation/coreml/mlcomputeunits/cpuandneuralengine) requests. CPU-only and CPU/GPU configurations use the original framework. The bridge also defers CPU-only prediction options, custom output buffers, incompatible tensors and failed NPU requests to Core ML. Whether the original framework can run a particular model depends on the guest runtime.

### Supported models

- The standard launcher checks the executable and embedded frameworks for Core ML imports. It scans up to 8,192 bundle entries and examines up to 16 compiled `.mlmodelc` bundles containing a textual `model.mil`. Static `main` programs with one contiguous Float16 or Float32 multi-array input and output are eligible. The converter checks published feature metadata when present.
- [The converter](../tools/coreml.py) accepts a subset of MIL 1.x including linear layers, convolutions, batch normalization, common activations, casting, elementwise arithmetic, slicing, reshape, transpose, squeeze and dimension expansion. It validates weight records, shapes and output types before staging OpenVINO IR. Limits include 512 KiB and 512 nonempty lines per program and 16,777,216 aggregate declared elements across its statements.
- The temporary runtime exposes a model catalog and the guest bridge. Converted weights and IR stay outside guest mounts. The host compiles each selected model on its first eligible load and reuses its inference request until process exit.
- For standalone IPAs, dynamic shapes, image and classifier interfaces, encrypted or downloaded models, alternate entry points and unsupported operations stay with Core ML. System Mode uses the separate firmware catalog below.

Run the conversion checks without firmware, then exercise a temporary IPA with a prepared sysroot and a real NPU. The test application imports only system frameworks. It uses two models and checks their outputs, device selection, request reuse and exclusions.

```powershell
./iNT/.venv/Scripts/python.exe ./iNT/tests/test_coreml.py
./iNT/.venv/Scripts/python.exe ./iNT/tests/coreml_app.py $sysroot
```

Add `--model PATH` for each local `.mlmodelc` directory to test. The probe places a copy in a temporary IPA, sends a deterministic input through Core ML, then reports the maximum absolute difference from the OpenVINO CPU backend running the same converted graph. This checks device execution and tensor transfers. It does not measure speedup or validate conversion against Apple hardware.

## System Mode and text scanning

After an x64 `./build.ps1 -Npu` build, the launcher and `./wsapple.ps1 ios --boot` prepare a per-session catalog from the selected iOS firmware. The host selects an ARM64 or ARM64e bridge only for verified platform applications, extensions and services launched by launchd with a supported Core ML or Vision framework dependency. An exec replaces this selection. The local `org.iuwp.npu` lookup leaves Apple service names with launchd. The guest sees the bridge and catalog through a read-only mount. Converted weights remain on Windows.

The full 24C69 firmware preparation includes Vision and text recognition resources. To add missing files to an older installation without booting it, supply its matching IPSW and System Mode root. The extractor checks the system version and launchd database first.

```powershell
./iNT/.venv/Scripts/python.exe ./iNT/tools/firmware/phase5a_services.py $ipsw $sysroot --device d27ap --extractor ./iNT/build/iuwp-firmware.exe --vision-only
```

System Mode scans framework resources for up to 128 compiled bundles and stages up to 16 supported models, prioritizing TextRecognition and Vision. The image path accepts static 32BGRA [Core ML image buffers](https://developer.apple.com/documentation/coreml/mlfeaturevalue/imagebuffervalue). It preserves row stride and raw channel order and runs the model's own preprocessing, including conversion of [block-quantized constants](https://github.com/apple/coremltools/blob/main/coremltools/converters/mil/mil/ops/defs/iOS18/compression.py). It packs up to 16 named tensor outputs into one inference and restores each feature's declared shape and precision. Image programs are bounded to 512 KiB, 2,048 statements and 134,217,728 aggregate declared elements.

The 24C69 text detector ships an Espresso description without portable weights. For this layout the converter looks for a unique MIL variant in the same framework of a prepared macOS workspace under `.local`. It checks the model identifier, training description, conversion metadata, image schema and every output name and shape. The 26C62 variant supplies FP16 maps widened to the iOS Float32 interface. Matching metadata does not establish numerical parity. To select a specific trusted companion, set `IUWP_COREML_COMPANION` to its `firmware/rootfs` directory. Set it to `0` to disable pairing. `IUWP_COREML_NPU=0` disables all automatic staging.

The acceleration boundary is a supported MLModel URL load and prediction. Text detection produces score maps. The guest still handles recognition, language selection and postprocessing. Direct private ANE calls, hardware-specific HWX programs, dynamic recognizers, and WSM guests are unsupported. Missing, ambiguous or incompatible models stay on the guest path. With `--trace`, `system-coreml slot=…` identifies a staged model and `system-coreml pid=…` identifies an eligible process. Only a completed `coreml-npu prediction` indicates actual execution.

## Explicit model client

For applications that use [npu.h](../src/guest/npu.h) and [npu.c](../src/guest/npu.c), an explicit `--npu-model` selects a single trusted ONNX or OpenVINO IR model and overrides automatic Core ML selection.

### Run the hardware check

Use PowerShell 7 from the workspace root with uv and a working Intel NPU driver. The first build and test download the toolchain, OpenVINO and the Darwin linker if needed.

```powershell
./build.ps1 -Npu
./iNT/.venv/Scripts/python.exe ./iNT/tests/npu.py
```

The test generates a small matrix multiplication and ReLU model, builds an ARM64 executable, checks error handling and compares two predictions against expected values. It requires real NPU execution. On an Intel Core Ultra 5 225H the host reported `NPU device=NPU.0 name=Intel(R) AI Boost input_bytes=64 output_bytes=32`. The device name and tensor sizes come from the runtime.

Replay the generated example with the workspace launcher. Exit code zero means the guest verified the results.

```powershell
./wsapple.ps1 ios --npu-model ./iNT/build/npu-probe.xml ./iNT/build/npu-probe
$LASTEXITCODE
```

With an application sysroot, add `--sysroot PATH` to the Python test to install and run a temporary IPA against the original iOS libSystem. The full `./build.ps1 -Npu -Test` suite also runs the hardware check. Ordinary builds and launches leave OpenVINO optional.

### Use a model

Compile the client source into the guest and link libSystem. Use a model with static shapes, one contiguous float32 input and one contiguous float32 output of at most 64 MiB each. For IR, keep the matching weights file beside the XML. Start a fresh process when changing models. Reusing a running window preserves its existing configuration.

```powershell
./wsapple.ps1 ipa run --sysroot $sysroot --npu-model $model $bundleId
./wsapple.ps1 ipa open --sysroot $sysroot --npu-model $model $ipa
```

Put the option before the executable or bundle identifier. Only the host chooses the model. The guest supplies input and output buffers in model order and handles preprocessing. Check both byte counts against the buffers before submitting.

```c
#include "npu.h"

int predict(const float* input, uint32_t inputBytes, float* output, uint32_t outputBytes) {
    IuwpNpuInfo sizes;
    int rc = iuwp_npu_info(&sizes);
    if (rc) return rc;
    if (sizes.inputBytes != inputBytes || sizes.outputBytes != outputBytes) return -1;
    return iuwp_npu_infer(input, output, sizes);
}
```

The calls are synchronous. Zero indicates success. Errors include a failed bootstrap lookup, invalid address (1), size mismatch (4), or inference failure (5). Use the output only after success. The unindexed client requires `--npu-model`. If the plug-in, driver or explicit model cannot be loaded, the requested launch fails with exit code 125. The host targets [OpenVINO NPU](https://docs.openvino.ai/2024/openvino-workflow/running-inference/inference-devices-and-modes/npu-device.html) directly and has no CPU or GPU fallback for explicit requests.
