# NPU inference for iNT applications

The Windows x64 host can run one trusted ONNX or OpenVINO IR model per application process. An ARM64 client calls a private Mach service through [npu.h](../src/guest/npu.h) and [npu.c](../src/guest/npu.c). This interface requires an application built to use it. Existing Core ML calls, Apple Neural Engine device discovery, system boot and WSM are outside its scope.

## Run the hardware check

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

## Use a model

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

The calls are synchronous. Zero indicates success. Errors include a failed bootstrap lookup, invalid address (1), size mismatch (4), or inference failure (5). Use the output only after success. Without `--npu-model` the service is unavailable. If the plug-in, driver or model cannot be loaded, the requested launch fails with exit code 125. The host targets [OpenVINO NPU](https://docs.openvino.ai/2024/openvino-workflow/running-inference/inference-devices-and-modes/npu-device.html) directly and has no CPU or GPU fallback for these requests.
