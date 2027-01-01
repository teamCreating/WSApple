"""Install a Core ML-only IPA and verify automatic acceleration via the standard launcher."""
import argparse
import os
import plistlib
import stat
from pathlib import Path
import subprocess
import sys
import tempfile
import zipfile

from bridge import BUILD, COREML_INPUTS, ROOT, build_library
from ipa import package
from tools import coreml, ipa


def program(factor):
    weights = [factor * x for x in (1, 2, 3, 4)]
    return f"""program(1.3)
{{
    func main<ios16>(tensor<fp32, [1, 4]> samples) {{
        tensor<fp32, [2, 4]> w = const()[name = string("w"), val = tensor<fp32, [2, 4]>([{weights}, [-1, -1, -1, -1]])];
        tensor<fp32, [1, 2]> z = linear(weight = w, x = samples);
        tensor<fp32, [1, 2]> scores = relu(x = z);
    }} -> (scores);
}}
"""


def compare_model(folder, sysroot, image):
    import numpy as np
    import openvino as ov

    ipa.directory(folder)
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        xml = root / "model.xml"
        info = coreml.convert(folder, ipa.checked, xml)
        archive = root / "local.ipa"
        package(archive, "org.iuwp.test.fixture", image=image)
        with zipfile.ZipFile(archive, "a") as z:
            z.writestr("Payload/Counter.app/Fixture.plist", plistlib.dumps(info))
            for path in folder.rglob("*"):
                if stat.S_ISREG(ipa.checked(path).st_mode):
                    z.write(path, "Payload/Counter.app/Fixture.mlmodelc/" + path.relative_to(folder).as_posix())
        p = subprocess.run([sys.executable, ROOT / "tools/ipa.py", "--library", root / "apps",
                            "open", "--headless", "--sysroot", sysroot, "--trace-services", archive],
                           capture_output=True, timeout=90)
        assert p.returncode == 0 and b"coreml-npu prediction" in p.stderr, (p.returncode, p.stderr[-1200:])
        shape = info["inputShape"]
        x = (np.arange(np.prod(shape)) % 7 - 3).reshape(shape).astype(np.float32)
        expected = ov.Core().compile_model(xml, "CPU")([x])[0].flatten()
        actual = np.frombuffer(p.stdout, dtype=coreml.FLOATS[info["outputType"]][0]).astype(np.float32)
        assert expected.size == actual.size and np.isfinite(actual).all()
        print(folder.name, "elements", actual.size, "maximum absolute difference", np.max(np.abs(actual - expected)))


def main(sysroot, models):
    build_library("coreml-probe", ["tests/system/coreml.m"], COREML_INPUTS, executable=True,
                  output_directory=BUILD)
    identifier = "org.iuwp.test.ml"
    image = (BUILD / "coreml-probe").read_bytes()
    assert b"iuwp_npu" not in image
    with tempfile.TemporaryDirectory() as tmp:
        archive = Path(tmp) / "CoreML.ipa"
        package(archive, identifier, image=image)
        with zipfile.ZipFile(archive, "a") as z:
            for name, scale in (("First", 1), ("Models/Second", 2)):
                z.writestr(f"Payload/Counter.app/{name}.mlmodelc/model.mil", program(scale))
        cli = [sys.executable, ROOT / "tools/ipa.py", "--library", Path(tmp) / "lib"]
        options = ["--sysroot", sysroot, "--trace-services", "--timeout-ms", "30000"]
        p = subprocess.run([*cli, "open", "--headless", *options, archive], capture_output=True, timeout=60)
        print(p.stderr.decode(errors="replace")[-2200:])
        assert p.returncode == 0, p.returncode
        assert p.stderr.count(b"coreml-npu prediction slot=") == 5
        assert p.stderr.count(b"NPU device=NPU") == 2
        launch = [*cli, "run", *options, identifier]
        for units in ("0", "1"):
            p = subprocess.run([*launch, units], capture_output=True, timeout=60)
            assert not p.returncode and b"NPU device=" not in p.stderr, (p.returncode, p.stderr[-1000:])
        p = subprocess.run([*launch, "3"], capture_output=True, timeout=60,
                           env=dict(os.environ, IUWP_COREML_NPU="0"))
        assert not p.returncode and b"org.iuwp.npu" not in p.stderr, (p.returncode, p.stderr[-1000:])
        print("Core ML default and CPU+ANE predictions and CPU/GPU exclusions passed")
    for model in models:
        compare_model(model, sysroot, image)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("sysroot", type=Path)
    parser.add_argument("--model", type=Path, action="append", default=[], help="local compiled .mlmodelc directory")
    args = parser.parse_args()
    main(args.sysroot, args.model)
