"""Stage static Core ML programs from the selected System Mode firmware."""
import argparse
import json
from math import prod
import os
from pathlib import Path
import plistlib
import re
import shutil
import stat
import struct
import sys

if __package__:
    from . import coreml as mil
    from .ipa import checked
else:
    import coreml as mil
    from ipa import checked

require = mil.require
BUILD = Path(__file__).resolve().parents[1] / "build"
# The detector owns channel selection and preprocessing in its MIL graph.
IMAGE = re.compile(rf"func main<ios\d+>\(pixel_buffer<FMT_32BGRA, shape=\[(\d+), (\d+)\]> ({mil.NAME})\)\s*\{{")
OUTPUTS = re.compile(rf"\}}\s*->\s*\(({mil.NAME}(?:, {mil.NAME})*)\);")
QUANT = re.compile(rf"({mil.TYPE}) ({mil.NAME}) = constexpr_blockwise_shift_scale\((.*)\);")
WEIGHT = re.compile(rf"(data|offset|scale) = ({mil.TYPE})\(({mil.BLOB.pattern}|[\[\]0-9., eE+-]+)\)")
CONCAT = re.compile(rf"({mil.TYPE}) ({mil.NAME}) = concat\(axis = ({mil.NAME}|int32\(-?\d+\)), "
                    rf"interleave = ({mil.NAME}|bool\(false\)), values = \(({mil.NAME}(?:, {mil.NAME})+)\)\)"
                    r'(?:\[name = tensor<string, \[\]>\("[^"]*"\)\])?;')


def dequantize(body, kind, shape, folder, np):
    # Expand block scales only after checking every dimension. Subtract in
    # float32 to avoid unsigned wrap, and round to the declared precision once.
    weights = {}
    while body:
        match = WEIGHT.match(body)
        require(match and match[1] not in weights)
        name, spec, blob = match[1], match[2], match[3]
        dtype, dims = mil.tensor(spec)
        require(dtype == (kind if name == "scale" else "uint8") and len(dims) == len(shape))
        require(all(a % b == 0 for a, b in zip(shape, dims)))
        weights[name] = mil.constant(spec, f"val = {spec}({blob})", folder, checked, np)
        body = body[match.end():]
        if body:
            require(body.startswith(", ") and len(body) > 2)
            body = body[2:]
    data, offset, scale = (weights[k] for k in ("data", "offset", "scale"))
    require(data.shape == shape and offset.shape == scale.shape)
    for axis, (size, blocks) in enumerate(zip(shape, scale.shape)):
        if size != blocks and blocks > 1:
            offset = np.repeat(offset, size // blocks, axis=axis)
            scale = np.repeat(scale, size // blocks, axis=axis)
    return ((data.astype(np.float32) - offset) * scale.astype(np.float32)).astype(scale.dtype)


def read_json(path):
    entry = checked(path)
    require(stat.S_ISREG(entry.st_mode) and entry.st_size <= 1 << 20)
    return json.loads(path.read_text(encoding="utf-8"))


def metadata(folder):
    records = read_json(folder / "metadata.json")
    require(isinstance(records, list) and len(records) == 1 and isinstance(records[0], dict))
    model = records[0]
    require(not model.get("stateSchema") and not int(model.get("isUpdatable", 0)))
    return model


def image_schema(folder, name, height, width, outputs):
    model = metadata(folder)
    field, = model["inputSchema"]
    require(isinstance(field, dict) and field["name"] == name and field["type"] == "Image")
    require(int(field["width"]) == width and int(field["height"]) == height and field["colorspace"] == "BGR")
    require(not int(field.get("isOptional", 0)) and not int(field.get("hasSizeFlexibility", 0)))
    fields = {f["name"]: f for f in model["outputSchema"] if isinstance(f, dict)}
    require(len(fields) == len(model["outputSchema"]) == len(outputs))
    for output in outputs:
        field = fields[output["name"]]
        require(field["type"] == "MultiArray" and not int(field.get("isOptional", 0)))
        require(not int(field.get("hasShapeFlexibility", 0)))
        require(field["dataType"] == {"fp16": "Float16", "fp32": "Float32"}[output["type"]])
        require(json.loads(field["shape"]) == list(output["shape"]))
    return dict(input=name, width=width, height=height, outputs=outputs)


def convert_image(folder, lines, start, target, guest=None):
    import numpy as np
    import openvino as ov
    from openvino import opset13 as op

    end = OUTPUTS.fullmatch(lines[-2])
    require(end)
    names = end[1].split(", ")
    require(len(set(names)) == len(names) <= 16)
    height, width, source = int(start[1]), int(start[2]), start[3]
    require(height > 0 and width > 0 and 4 * height * width <= mil.MAX_ELEMENTS)
    pixels = re.fullmatch(rf"({mil.TYPE}) ({mil.NAME}) = pixel_buffer_to_tensor\(input={source}\);", lines[3])
    require(pixels and mil.tensor(pixels[1]) == ("uint8", (4, height, width)))
    param = op.parameter([4, height, width], np.float32, name=source)
    nodes = {pixels[2]: op.convert(param, np.uint8)}
    heads = {}
    elements = 0
    for line in lines[4:-2]:
        quant = QUANT.fullmatch(line)
        concat = CONCAT.fullmatch(line)
        match = quant or concat or mil.STATEMENT.fullmatch(line)
        require(match)
        spec, key = match[1], match[2]
        require(key not in nodes and key != source)
        kind, shape = mil.tensor(spec)
        elements += prod(shape)
        require(elements <= 8 * mil.MAX_ELEMENTS)
        if quant:
            require(kind in mil.FLOATS and shape)
            result = dequantize(quant[3], kind, shape, folder, np)
        elif concat:
            axis, interleave, values = concat[3], concat[4], concat[5].split(", ")
            require(interleave == "bool(false)" or not nodes[interleave].item())
            axis = int(axis[6:-1]) if axis.startswith("int32(") else nodes[axis].item()
            require(2 <= len(values) <= 32 and kind in mil.FLOATS)
            result = op.concat([nodes[v] for v in values], axis)
            require(tuple(result.get_output_shape(0)) == shape)
            require(result.get_output_element_type(0).to_dtype() == np.dtype(mil.FLOATS[kind][0]))
        else:
            name, pairs, attrs = match[3], match[4], match[5]
            if name == "const":
                require(not pairs and attrs)
                result = mil.constant(spec, attrs, folder, checked, np)
            else:
                require(kind in mil.FLOATS or (name == "expand_dims" and kind == "uint8"))
                require(not attrs or re.fullmatch(r'name = (?:string|tensor<string, \[\]>)\("[^"]*"\)', attrs))
                args = {}
                for item in pairs.split(","):
                    arg, value = map(str.strip, item.split("="))
                    require(arg not in args)
                    args[arg] = nodes[value]
                result = mil.operation(name, args, kind, shape, op, np)
        nodes[key] = result
        if key in names:
            require(kind in mil.FLOATS and shape and hasattr(result, "get_output_shape"))
            heads[key] = dict(name=key, type=kind, shape=shape)

    outputs = [heads[key] for key in names]
    require(sum(prod(head["shape"]) for head in outputs) <= mil.MAX_ELEMENTS)
    description = image_schema(folder, source, height, width, outputs)
    if guest is not None:
        # Validate the *guest* schema before publishing anything. Transport
        # values are already widened to float32 at the graph boundary.
        widened = [dict(head, type="fp32") for head in outputs]
        description = image_schema(guest, source, height, width, widened)
    # One NPU request per image, even when the detector returns multiple maps.
    flat = [op.reshape(op.convert(nodes[key], np.float32), np.array([-1], np.int64), False) for key in names]
    output = op.concat(flat, 0) if len(flat) > 1 else flat[0]
    ov.save_model(ov.Model([output], [param]), target, compress_to_fp16=False)
    return description


def convert(folder, target):
    lines = mil.program_lines(folder, checked, limit=2048)
    if start := IMAGE.fullmatch(lines[2]):
        return convert_image(folder, lines, start, target)
    return mil.convert(folder, checked, target)


def frameworks(root):
    # Prioritize text recognition, then other Vision resources before the
    # general framework inventory. Never follow a reparse point into Data.
    library = root / "System" / "Library"
    for parent in (root / "System", library):
        require(stat.S_ISDIR(checked(parent).st_mode))
    found = []
    for group in ("PrivateFrameworks", "Frameworks"):
        directory = library / group
        try:
            require(stat.S_ISDIR(checked(directory).st_mode))
        except FileNotFoundError:
            continue
        for path in directory.glob("*.framework"):
            if len(found) >= 8192:
                break
            found.append(path)
    return sorted(found, key=lambda p: (p.stem != "TextRecognition", not p.stem.startswith("Vision"), p.name))


def bundles(root, selected=None):
    budget = 65536
    for framework in (frameworks(root) if selected is None else selected):
        pending = [(framework, 0)]
        while pending:
            directory, depth = pending.pop()
            try:
                if not stat.S_ISDIR(checked(directory).st_mode):
                    continue
                if directory.name.endswith((".mlmodelc", ".mlmodelc.bundle")):
                    yield directory
                    continue
                if depth >= 5:
                    continue
                for child in directory.iterdir():
                    budget -= 1
                    if budget < 0:
                        return
                    if child.suffix in (".bundle", ".mlmodelc") or child.name in ("Resources", "Versions", "A"):
                        pending.append((child, depth + 1))
            except (OSError, ValueError):
                continue


def companion_roots():
    # Only consider host-prepared, in-place workspaces. Never take a path from
    # a guest model or follow an inventory's system pointer outside its root.
    override = os.environ.get("IUWP_COREML_COMPANION")
    if override:
        if override != "0":
            yield Path(override).resolve(strict=True)
        return
    local = BUILD.parents[1] / ".local"
    if not local.is_dir() or not stat.S_ISDIR(checked(local).st_mode):
        return
    for index, workspace in enumerate(local.iterdir()):
        if index >= 512:
            break
        try:
            if not stat.S_ISDIR(checked(workspace).st_mode):
                continue
            info = read_json(workspace / "workspace.json")["firmware"]
            root = workspace / "firmware" / "rootfs"
            if (info["platform"] == "macos" and Path(info["system"]) == root and
                    stat.S_ISDIR(checked(root.parent).st_mode) and stat.S_ISDIR(checked(root).st_mode)):
                yield root
        except (OSError, ValueError, KeyError, TypeError):
            continue


def companion_model(folder, root, target, companions):
    # Some iOS Espresso bundles ship the graph and an ANE binary but omit
    # portable weights. Pair only the same training revision, never a name.
    graph = read_json(folder / "model.espresso.net")
    token = graph["properties"]["mldb_token"]
    require(isinstance(token, str) and token and graph["storage"] == "model.espresso.weights_nonane")
    model = metadata(folder)
    require(model["shortDescription"] and model["method"] == "predict")
    framework = next(parent for parent in folder.parents if parent.suffix == ".framework")
    matches = []
    for system in companions:
        parent = system
        try:
            for part in framework.relative_to(root).parts:
                parent = parent / part
                require(stat.S_ISDIR(checked(parent).st_mode))
        except (OSError, ValueError):
            continue
        for candidate in bundles(system, [parent]):
            try:
                other = metadata(candidate)
                if (other["userDefinedMetadata"]["mldb_token"] == token and
                        other["shortDescription"] == model["shortDescription"] and
                        other["inputSchema"] == model["inputSchema"] and
                        all(other["userDefinedMetadata"].get(k) == v for k, v in model["userDefinedMetadata"].items())):
                    matches.append(candidate)
            except (OSError, ValueError, TypeError, KeyError):
                continue
    require(len(matches) == 1)
    lines = mil.program_lines(matches[0], checked, limit=2048)
    start = IMAGE.fullmatch(lines[2])
    require(start)
    return convert_image(matches[0], lines, start, target, guest=folder)


def stage(root, output, runtime=BUILD / "Runtime", *, verbose=False):
    models = output / "models"
    models.mkdir()
    catalog = {}
    companions = None
    for index, folder in enumerate(bundles(root)):
        if index >= 128 or len(catalog) >= 16:
            break
        slot = len(catalog) + 1
        try:
            target = models / f"{slot}.xml"
            try:
                checked(folder / "model.mil")
            except FileNotFoundError:
                if companions is None:
                    companions = list(companion_roots())
                info = companion_model(folder, root, target, companions)
            else:
                info = convert(folder, target)
        except (OSError, ValueError, KeyError, TypeError, OverflowError, RuntimeError, struct.error,
                AttributeError, ImportError, IndexError) as error:
            if verbose:
                print(f"Core ML skipped {folder.name}: {error}", file=sys.stderr)
            continue
        path = "/" + folder.relative_to(root).as_posix()
        catalog[path] = dict(info, slot=slot)
        print(f"system-coreml slot={slot} path={path}", file=sys.stderr)
    if catalog:
        for arch, source in (("arm64", runtime), ("arm64e", runtime / "System")):
            directory = output / arch
            directory.mkdir()
            shutil.copyfile(source / "iUWPCoreML.dylib", directory / "iUWPCoreML.dylib")
            (directory / "CoreML.plist").write_bytes(plistlib.dumps(catalog))
    return catalog


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("sysroot", type=Path)
    parser.add_argument("output", type=Path, help="empty host-only session directory")
    parser.add_argument("--verbose", action="store_true")
    args = parser.parse_args()
    stage(args.sysroot.resolve(strict=True), args.output, verbose=args.verbose)
