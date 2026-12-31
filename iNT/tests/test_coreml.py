"""Core ML conversion and rejection checks without firmware or an NPU."""
from pathlib import Path
import json
import os
import plistlib
import struct
import tempfile
import unittest

try:
    import numpy as np
    import openvino as ov
except ModuleNotFoundError:
    if __name__ == "__main__":
        raise
    raise unittest.SkipTest("optional NPU build dependencies are unavailable")

from coreml_app import program
from tools import coreml, ipa


class Conversion(unittest.TestCase):
    def setUp(self):
        tmp = self.enterContext(tempfile.TemporaryDirectory())
        self.root = Path(tmp)
        self.folder = self.root / "App" / "Models" / "Test.mlmodelc"
        self.folder.mkdir(parents=True)
        self.model = self.folder / "model.mil"
        self.target = self.root / "test.xml"

    def convert(self, source):
        self.model.write_text(source, encoding="utf-8")
        return coreml.convert(self.folder, ipa.checked, self.target)

    def test_dense(self):
        info = self.convert(program(2))
        self.assertEqual((info["input"], info["output"]), ("samples", "scores"))
        net = ov.Core().compile_model(self.target, "CPU")
        np.testing.assert_array_equal(net([np.array([[1, 2, 3, 4]], np.float32)])[0], [[60, 0]])

    def test_external_weights(self):
        source = program(1).replace("fp32", "fp16").replace(
            "[[1, 2, 3, 4], [-1, -1, -1, -1]]",
            'BLOBFILE(path = string("@model_path/weights/w.bin"), offset = uint64(64))')
        weights = self.folder / "weights"
        weights.mkdir()
        file = weights / "w.bin"
        header = bytes(64) + struct.pack("<IIQQ", 0xdeadbeef, 1, 16, 128) + bytes(40)
        file.write_bytes(header + np.arange(8, dtype=np.float16).tobytes())
        info = self.convert(source)
        self.assertEqual(info["outputType"], "fp16")
        net = ov.Core().compile_model(self.target, "CPU")
        np.testing.assert_array_equal(net([np.ones((1, 4), np.float32)])[0], [[6, 22]])
        file.write_bytes(header)
        with self.assertRaises(ValueError):
            self.convert(source)
        with self.assertRaises(ValueError):
            self.convert(source.replace("weights/w.bin", "weights/../w.bin"))
        os.link(file, self.root / "linked.bin")
        with self.assertRaisesRegex(ValueError, "unexpected link"):
            self.convert(source)

    def test_schema_and_shape(self):
        for source in (program(1).replace("[1, 4]", "[?, 4]"),
                       program(1).replace("[1, 4]", "[1, 16777217]"),
                       program(1).replace("[1, 2]", "[2, 1]"),
                       program(1).replace("relu(x = z)", "relu(x = z, extra = samples)")):
            with self.assertRaises(ValueError):
                self.convert(source)
        (self.folder / "metadata.json").write_text(json.dumps([{"inputSchema": [{"type": "Image"}]}]))
        with self.assertRaises(ValueError):
            self.convert(program(1))

    def test_catalog_skips_unsupported_siblings(self):
        self.model.write_text(program(1))
        unsupported = self.folder.parent / "Other.mlmodelc"
        unsupported.mkdir()
        (unsupported / "model.mil").write_text(program(1).replace("relu", "custom_layer"))
        temp = self.root / "stage"
        runtime = temp / "Runtime"
        runtime.mkdir(parents=True)
        lib = self.root / "bridge.dylib"
        lib.touch()
        self.assertTrue(coreml.stage(self.root / "App", temp, lib, ipa.checked))
        catalog = plistlib.loads((runtime / "CoreML.plist").read_bytes())
        self.assertEqual(list(catalog), ["/App/Models/Test.mlmodelc"])
        self.assertFalse(list(runtime.glob("*.xml")))


if __name__ == "__main__":
    unittest.main()
