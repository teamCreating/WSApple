"""Isolated, read-only accelerator probes for the Windows launcher."""
import ctypes as c
import json
import os
from pathlib import Path
import sys

BUILD = Path.cwd() / "iNT/build"
# Match the host's restricted DLL search paths.
SYSTEM32 = 0x800
DLL_DIRECTORY = 0x100


def devices(device_class):
    """List present PnP devices even when the optional backend isn't installed."""
    api = c.WinDLL("setupapi", use_last_error=True)

    class Device(c.Structure):
        _fields_ = [("size", c.c_uint), ("guid", c.c_byte * 16),
                    ("instance", c.c_uint), ("reserved", c.c_void_p)]

    guid = (c.c_byte * 16)()
    count = c.c_uint()
    if not api.SetupDiClassGuidsFromNameW(device_class, guid, 1, c.byref(count)) or not count.value:
        return ""
    api.SetupDiGetClassDevsW.restype = c.c_void_p
    handle = c.c_void_p(api.SetupDiGetClassDevsW(guid, None, None, 2))  # DIGCF_PRESENT
    if handle.value == c.c_void_p(-1).value:
        return ""
    try:
        names = []
        info = Device(c.sizeof(Device))
        index = 0
        while api.SetupDiEnumDeviceInfo(handle, index, c.byref(info)):
            index += 1
            name = c.create_unicode_buffer(512)
            for prop in (12, 0):  # SPDRP_FRIENDLYNAME, SPDRP_DEVICEDESC
                if api.SetupDiGetDeviceRegistryPropertyW(handle, c.byref(info), prop, None,
                                                         name, c.sizeof(name), None):
                    names.append(name.value)
                    break
        return ", ".join(names)
    finally:
        api.SetupDiDestroyDeviceInfoList(handle)


def gpu():
    # Never load a user-specified DLL just because the launcher was opened.
    if os.environ.get("WSM_REIMS_DLL"):
        return "Custom", ""
    dll = BUILD / "wsm_reims.dll"
    bundle = BUILD / "Runtime/System/iUWPGPU.bundle"
    if not all(p.is_file() for p in (BUILD / "iuwp.exe", dll, bundle / "Info.plist", bundle / "iUWPGPU")):
        return "Missing", ""
    bridge = c.CDLL(str(dll), winmode=SYSTEM32)
    for symbol in ("wsm_reims_client_v1", "wsm_reims_close_v1", "wsm_reims_command_v1",
                   "wsm_reims_import_shared_v1", "wsm_reims_adapter_luid_v1"):
        getattr(bridge, symbol)
    name = c.create_string_buffer(512)
    if bridge.wsm_reims_device_name_v1(name, len(name)):
        return "Unavailable", ""
    pixel = c.create_string_buffer(4)
    clear = bridge.wsm_reims_clear_bgra_v1
    clear.argtypes = [c.c_uint] * 3 + [c.c_double] * 4 + [c.c_void_p]
    ok = clear(1, 1, 4, 1, 0, 0, 1, pixel) == 0 and pixel.raw == bytes((0, 0, 255, 255))
    return "Ready" if ok else "Unavailable", name.value.decode("utf-8", "replace")


def npu():
    if os.environ.get("IUWP_COREML_NPU") == "0":
        return "Disabled", ""
    folder = BUILD / "npu"
    plugin = folder / "iuwp_npu.dll"
    required = (BUILD / "iuwp.exe", plugin, folder / "openvino_c.dll", folder / "openvino_intel_npu_plugin.dll",
                BUILD / "Runtime/iUWPCoreML.dylib", BUILD.parent / "tools/coreml.py", BUILD.parent / "tools/ipa.py")
    if not all(p.is_file() for p in required):
        return "Missing", ""
    mode = SYSTEM32 | DLL_DIRECTORY
    backend = c.CDLL(str(plugin), winmode=mode)
    getattr(backend, "iuwp_npu_open_v1")
    ov = c.CDLL(str(folder / "openvino_c.dll"), winmode=mode)
    core = c.c_void_p()
    if ov.ov_core_create(c.byref(core)):
        return "Failed", ""

    def read(key):
        value = c.c_char_p()
        if ov.ov_core_get_property(core, b"NPU", key, c.byref(value)):
            raise OSError("OpenVINO device query failed")
        try:
            return (value.value or b"").decode("utf-8", "replace").strip()
        finally:
            ov.ov_free(value)

    try:
        if not read(b"AVAILABLE_DEVICES"):
            return "Unavailable", ""
        return "Ready", read(b"FULL_DEVICE_NAME")
    finally:
        ov.ov_core_free(core)


def probe(kind):
    try:
        status, name = {"gpu": gpu, "npu": npu}[kind]()
    except (AttributeError, OSError):
        status, name = "Failed", ""
    if not name:
        name = devices("ComputeAccelerator" if kind == "npu" else "Display")
    return {"status": status, "name": name}


if __name__ == "__main__":
    print(json.dumps(probe(sys.argv[1])))
