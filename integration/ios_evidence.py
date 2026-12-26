"""Windows and iOS identity shared by the window and Metal evidence collectors."""
import json
import subprocess
import time


def experiment_metadata(firmware, guest_model):
    host_command = ("$cs=Get-CimInstance Win32_ComputerSystem; "
                    "$cpu=(Get-CimInstance Win32_Processor | Select-Object -First 1 -ExpandProperty Name); "
                    "$os=Get-CimInstance Win32_OperatingSystem; "
                    "@{model=$cs.Model; manufacturer=$cs.Manufacturer; cpu=$cpu; "
                    "os=$os.Caption; build=$os.BuildNumber; "
                    "architecture=[Runtime.InteropServices.RuntimeInformation]::OSArchitecture.ToString()} "
                    "| ConvertTo-Json -Compress")
    host = json.loads(subprocess.check_output(
        ["pwsh", "-NoProfile", "-NonInteractive", "-Command", host_command], text=True))
    return {
        "timestamp_utc": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
        "host": host,
        "guest_model_label": guest_model,
        "guest_os": {key: firmware[key] for key in ("version", "build")},
    }
