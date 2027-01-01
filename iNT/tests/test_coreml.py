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
from tools import coreml, ipa, system_coreml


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

    def test_system_image_pairing(self):
        framework = Path("System/Library/PrivateFrameworks/Example.framework")
        ios = self.root / "iOS"
        companion = self.root / "companion"
        guest = ios / framework / "Detector.mlmodelc.bundle"
        source = companion / framework / "Resources" / "Network.mlmodelc"
        for folder in (guest, source):
            folder.mkdir(parents=True)
        graph = dict(storage="model.espresso.weights_nonane", properties=dict(mldb_token="test-token"))
        (guest / "model.espresso.net").write_text(json.dumps(graph))
        (source / "model.mil").write_text("""program(1.2)
{
    func main<ios18>(pixel_buffer<FMT_32BGRA, shape=[2, 3]> pixels) {
        tensor<uint8, [4, 2, 3]> raw = pixel_buffer_to_tensor(input=pixels);
        string dtype = const()[val = string("fp16")];
        tensor<fp16, [4, 2, 3]> first = cast(dtype = dtype, x = raw);
        tensor<fp16, [4, 2, 3]> second = relu(x = first);
    } -> (second, first);
}
""")
        def schema(dtype, token=None):
            return [dict(method="predict", shortDescription="training revision",
                         userDefinedMetadata=dict(mldb_token=token) if token else {},
                         inputSchema=[dict(name="pixels", type="Image", width=3, height=2, colorspace="BGR")],
                         outputSchema=[dict(name=name, type="MultiArray", dataType=dtype, shape="[4, 2, 3]")
                                       for name in ("first", "second")])]

        guest_schema = schema("Float32")
        (guest / "metadata.json").write_text(json.dumps(guest_schema))

        def pair():
            return system_coreml.companion_model(guest, ios, self.target, [companion])

        self.assertEqual(list(system_coreml.bundles(ios)), [guest])
        (source / "metadata.json").write_text(json.dumps(schema("Float16", "other-token")))
        with self.assertRaises(ValueError):
            pair()
        (source / "metadata.json").write_text(json.dumps(schema("Float16", "test-token")))
        guest_schema[0]["outputSchema"][0]["shape"] = "[4, 3, 2]"
        (guest / "metadata.json").write_text(json.dumps(guest_schema))
        with self.assertRaises(ValueError):
            pair()
        self.assertFalse(self.target.exists())
        (guest / "metadata.json").write_text(json.dumps(schema("Float32")))
        info = pair()
        self.assertEqual([(f["name"], f["type"]) for f in info["outputs"]],
                         [("second", "fp32"), ("first", "fp32")])
        self.assertEqual(list(ov.Core().read_model(self.target).output().shape), [48])

    def test_unsigned_block_weights(self):
        body = ("data = tensor<uint8, [4]>([0, 128, 4, 8]), "
                "offset = tensor<uint8, [2]>([128, 6]), scale = tensor<fp16, [2]>([0.5, 2])")
        result = system_coreml.dequantize(body, "fp16", (4,), self.folder, np)
        np.testing.assert_array_equal(result, [-64, 0, -4, 4])
        with self.assertRaises(ValueError):
            system_coreml.dequantize(body.replace("128", "256"), "fp16", (4,), self.folder, np)


if __name__ == "__main__":
    unittest.main()
