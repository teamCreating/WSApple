"""Lower a bounded, static subset of compiled Core ML programs to OpenVINO IR."""
import json
from math import prod
import plistlib
import re
import shutil
import stat
import struct

# Both the original tensor<scalar, []> and the newer scalar syntax occur in MIL.
NAME = r"[A-Za-z_][A-Za-z_0-9]*"
TYPE = r"(?:tensor<\w+,\s*\[[\d, ]*\]>|\w+)"
FUNCTION = re.compile(rf"func main<ios\d+>\(({TYPE}) ({NAME})\)\s*\{{")
RESULT = re.compile(rf"\}}\s*->\s*\(({NAME})\);")
STATEMENT = re.compile(rf"({TYPE}) ({NAME}) = (\w+)\(([^()]*)\)(?:\[(.*)\])?;")
BLOB = re.compile(r'BLOBFILE\(path = (?:string|tensor<string, \[\]>)\("@model_path/weights/([\w.-]+)"\), '
                  r'offset = (?:uint64|tensor<uint64, \[\]>)\((\d+)\)\)')
FLOATS = {"fp16": ("<f2", 1), "fp32": ("<f4", 2)}
STORAGE = {**FLOATS, "uint8": ("u1", 3)}
MAX_ELEMENTS = 1 << 24


def require(condition):
    if not condition:
        raise ValueError("unsupported Core ML program")


def tensor(spec):
    match = re.fullmatch(r"tensor<(\w+),\s*\[([\d, ]*)\]>", spec)
    if not match:
        return spec, ()
    shape = tuple(map(int, match[2].split(","))) if match[2] else ()
    require(len(shape) <= 5 and all(d > 0 for d in shape) and prod(shape) <= MAX_ELEMENTS)
    return match[1], shape


def constant(spec, attributes, folder, checked, np):
    kind, shape = tensor(spec)
    prefix, sep, value = attributes.partition("val = " + spec + "(")
    require(sep and value.endswith(")") and (not prefix or
            re.fullmatch(r'name = (?:string|tensor<string, \[\]>)\("[^"]*"\), ', prefix)))
    value = value[:-1]
    if kind == "string" and not shape:
        require(value in ('"fp16"', '"fp32"', '"valid"', '"custom"', '"same"', '"same_lower"'))
        return value[1:-1]
    if kind in ("int32", "bool"):
        require(len(shape) <= 1 and prod(shape) <= 10)
        if kind == "bool":
            flags = [{"true": True, "false": False}[i.strip()] for i in value.strip("[]").split(",")]
            return np.array(flags, dtype=np.bool_).reshape(shape)
        numbers = [int(i) for i in value.strip("[]").split(",")]
        require(len(numbers) == prod(shape))
        return np.array(numbers, dtype=np.int32).reshape(shape)
    dtype, code = STORAGE[kind]
    if blob := BLOB.fullmatch(value):
        weights = folder / "weights"
        require(stat.S_ISDIR(checked(weights).st_mode))
        require(blob[1] not in (".", "..") and blob[1].endswith(".bin"))
        path = weights / blob[1]
        entry = checked(path)
        offset = int(blob[2])
        require(stat.S_ISREG(entry.st_mode) and 64 <= offset <= entry.st_size - 64 and offset % 64 == 0)
        with path.open("rb") as stream:
            stream.seek(offset)
            magic, tag, length, start = struct.unpack("<IIQQ", stream.read(24))
            require(magic == 0xdeadbeef and tag == code and length == prod(shape) * np.dtype(dtype).itemsize)
            require(start == offset + 64 and start + length <= entry.st_size)
            stream.seek(start)
            return np.frombuffer(stream.read(length), dtype).reshape(shape)
    require(prod(shape) <= 4096)
    numbers = value.replace("[", "").replace("]", "").split(",")
    require(len(numbers) == prod(shape))
    if kind == "uint8":
        values = [int(x) for x in numbers]
        require(all(0 <= x <= 255 for x in values))
        return np.array(values, dtype).reshape(shape)
    return np.array([float.fromhex(x) if "0x" in x else float(x) for x in numbers], dtype).reshape(shape)


def operation(name, args, kind, shape, op, np):
    x = args.pop("x")
    require(hasattr(x, "get_output_shape"))

    def literal(key):
        data = args.pop(key)
        require(isinstance(data, np.ndarray))
        return data

    if name in ("avg_pool", "max_pool"):
        from openvino import opset1

        kernel, strides, pad = (literal(k).tolist() for k in ("kernel_sizes", "strides", "pad"))
        require(len(kernel) == len(strides) == 2 and len(pad) == 4 and min(kernel + strides) > 0 and min(pad) >= 0)
        mode = {"valid": "valid", "custom": "explicit", "same": "same_upper",
                "same_lower": "same_lower"}[args.pop("pad_type")]
        rounding = "ceil" if literal("ceil_mode").item() else "floor"
        if name == "avg_pool":
            result = op.avg_pool(x, strides, pad[::2], pad[1::2], kernel,
                                 bool(literal("exclude_padding_from_average").item()), rounding, mode)
        else:
            result = opset1.max_pool(x, strides, pad[::2], pad[1::2], kernel, rounding, mode)
    elif name == "reduce_mean":
        result = op.reduce_mean(x, op.constant(literal("axes")), bool(literal("keep_dims").item()))
    elif name == "clip":
        result = op.clamp(x, float(literal("alpha").item()), float(literal("beta").item()))
    elif name == "upsample_bilinear":
        scales = [literal("scale_factor_" + axis).item() for axis in ("height", "width")]
        require(len(shape) == 4 and all(s >= 1 and int(s) == s for s in scales))
        mode = "align_corners" if literal("align_corners").item() else "half_pixel"
        result = op.interpolate(x, np.array(scales, np.float32), "linear_onnx", "scales",
                                coordinate_transformation_mode=mode, axes=np.array([2, 3], np.int64))
    elif name == "linear":
        weights = args.pop("weight")
        require(isinstance(weights, np.ndarray) and weights.ndim == 2)
        result = op.matmul(x, op.constant(weights), False, True)
        if "bias" in args:
            bias = args.pop("bias")
            require(isinstance(bias, np.ndarray) and bias.shape == weights.shape[:1])
            result = op.add(result, op.constant(bias))
    elif name == "conv":
        weights = literal("weight")
        rank = weights.ndim - 2
        require(1 <= rank <= 3 and len(shape) == rank + 2)
        groups = int(literal("groups")) if "groups" in args else 1
        require(groups > 0 and weights.shape[0] % groups == 0)
        strides = literal("strides").tolist() if "strides" in args else [1] * rank
        dilations = literal("dilations").tolist() if "dilations" in args else [1] * rank
        pad = literal("pad").tolist() if "pad" in args else [0] * (rank * 2)
        require(len(strides) == len(dilations) == rank and len(pad) == rank * 2)
        require(min(strides + dilations) > 0 and min(pad) >= 0)
        mode = {"valid": "valid", "custom": "explicit", "same": "same_upper",
                "same_lower": "same_lower"}[args.pop("pad_type", "valid")]
        if groups != 1:
            weights = weights.reshape(groups, weights.shape[0] // groups, *weights.shape[1:])
        conv = op.convolution if groups == 1 else op.group_convolution
        result = conv(x, op.constant(weights), strides, pad[::2], pad[1::2], dilations, mode)
        if "bias" in args:
            bias = literal("bias")
            require(bias.shape == (shape[1],))
            result = op.add(result, op.constant(bias.reshape(1, -1, *([1] * rank))))
    elif name == "slice_by_index":
        begin, end = literal("begin"), literal("end")
        rank = len(x.get_output_shape(0))
        require(begin.shape == end.shape == (rank,))
        masks = [literal(k).astype(int).tolist() if k in args else [0] * rank
                 for k in ("begin_mask", "end_mask", "squeeze_mask")]
        require(all(len(mask) == rank for mask in masks))
        strides = literal("stride") if "stride" in args else np.ones_like(begin)
        result = op.strided_slice(x, begin, end, strides, masks[0], masks[1], shrink_axis_mask=masks[2])
    elif name in ("squeeze", "expand_dims", "transpose"):
        axes = literal("perm" if name == "transpose" else "axes")
        result = {"squeeze": op.squeeze, "expand_dims": op.unsqueeze,
                  "transpose": op.transpose}[name](x, op.constant(axes))
    elif name == "batch_norm":
        params = [op.constant(literal(k)) for k in ("gamma", "beta", "mean", "variance")]
        result = op.batch_norm_inference(x, *params, float(literal("epsilon")))
    elif name == "cast":
        require(args.pop("dtype") == kind)
        result = op.convert(x, np.dtype(FLOATS[kind][0]))
    elif name == "reshape":
        dims = args.pop("shape")
        require(isinstance(dims, np.ndarray) and tuple(dims) == shape)
        result = op.reshape(x, op.constant(dims), False)
    elif name == "leaky_relu":
        alpha = args.pop("alpha")
        require(isinstance(alpha, np.ndarray) and not alpha.shape)
        result = op.prelu(x, op.constant(alpha))
    elif name in ("add", "mul", "sub", "pow"):
        y = args.pop("y")
        result = {"add": op.add, "mul": op.multiply, "sub": op.subtract, "pow": op.power}[name](
            x, op.constant(y) if isinstance(y, np.ndarray) else y)
    elif name == "softmax":
        axis = args.pop("axis")
        require(isinstance(axis, np.ndarray) and not axis.shape)
        result = op.softmax(x, int(axis))
    else:
        result = {"relu": op.relu, "sigmoid": op.sigmoid, "tanh": op.tanh, "identity": lambda v: v}[name](x)
    require(not args and tuple(result.get_output_shape(0)) == shape)
    require(result.get_output_element_type(0).to_dtype() == np.dtype(STORAGE[kind][0]))
    return result


def program_lines(folder, checked, limit=512):
    path = folder / "model.mil"
    entry = checked(path)
    require(stat.S_ISREG(entry.st_mode) and 0 < entry.st_size <= 512 << 10)
    lines = [line.strip() for line in path.read_text(encoding="utf-8").splitlines()
             if line.strip() and not line.lstrip().startswith("//")]
    require(6 <= len(lines) <= limit and re.fullmatch(r"program\(1\.\d+\)", lines[0]) and lines[-1] == "}")
    if lines[1].startswith("[buildInfo = ") and lines[1].endswith("]"):
        del lines[1]
    require(len(lines) >= 6 and lines[1] == "{")
    return lines


def convert(folder, checked, target):
    lines = program_lines(folder, checked)
    start, end = FUNCTION.fullmatch(lines[2]), RESULT.fullmatch(lines[-2])
    require(start and end)
    input_type, input_shape = tensor(start[1])
    require(input_type in FLOATS and input_shape)
    # Ordinary launches never import the optional native packages.
    import numpy as np
    import openvino as ov
    from openvino import opset13 as op

    param = op.parameter(input_shape, np.float32, name=start[2])
    nodes = {start[2]: op.convert(param, np.float16) if input_type == "fp16" else param}
    elements = 0
    for line in lines[3:-2]:
        match = STATEMENT.fullmatch(line)
        require(match)
        spec, key, name, pairs, attrs = match.groups()
        require(key not in nodes)
        kind, shape = tensor(spec)
        elements += prod(shape)
        require(elements <= MAX_ELEMENTS)
        if name == "const":
            require(not pairs and attrs)
            nodes[key] = constant(spec, attrs, folder, checked, np)
        else:
            require(kind in FLOATS and (not attrs or re.fullmatch(r'name = (?:string|tensor<string, \[\]>)\("[^"]*"\)', attrs)))
            args = {}
            for item in pairs.split(","):
                arg, value = map(str.strip, item.split("="))
                require(arg not in args)
                args[arg] = nodes[value]
            nodes[key] = operation(name, args, kind, shape, op, np)
    require(key == end[1] and name != "const" and shape)
    interface = dict(input=start[2], output=key, inputShape=input_shape, outputShape=shape,
                     inputType=input_type, outputType=kind)
    # A tensor graph may sit behind an image or classifier interface. Only
    # intercept when the published feature schema agrees with both MIL ports.
    metadata = folder / "metadata.json"
    try:
        entry = checked(metadata)
    except FileNotFoundError:
        pass
    else:
        require(stat.S_ISREG(entry.st_mode) and entry.st_size <= 1 << 20)
        records = json.loads(metadata.read_text(encoding="utf-8"))
        require(isinstance(records, list) and len(records) == 1 and isinstance(records[0], dict))
        require(not records[0].get("stateSchema") and not int(records[0].get("isUpdatable", 0)))
        for port in ("input", "output"):
            schema = records[0][port + "Schema"]
            require(isinstance(schema, list) and len(schema) == 1 and isinstance(schema[0], dict))
            field = schema[0]
            require(field["type"] == "MultiArray" and field["name"] == interface[port])
            require(not int(field.get("isOptional", 0)) and not int(field.get("hasShapeFlexibility", 0)))
            require(field["dataType"] == {"fp16": "Float16", "fp32": "Float32"}[interface[port + "Type"]])
            require(json.loads(field["shape"]) == list(interface[port + "Shape"]))
    result = op.convert(nodes[key], np.float32) if kind == "fp16" else nodes[key]
    ov.save_model(ov.Model([result], [param]), target, compress_to_fp16=False)
    return interface


def bundles(folder, checked):
    pending = [folder]
    budget = 8192
    while pending:
        parent = pending.pop()
        for child in parent.iterdir():
            budget -= 1
            if budget < 0:
                return
            if not stat.S_ISDIR(checked(child).st_mode):
                continue
            if child.suffix == ".mlmodelc":
                yield child
            elif child.suffix not in (".appex", ".app", ".xpc"):
                pending.append(child)


def stage(folder, root, library, checked):
    models = root / "models"
    models.mkdir()
    catalog = {}
    for slot, bundle in enumerate(bundles(folder, checked), 1):
        if slot > 16:
            break
        try:
            description = convert(bundle, checked, models / f"{slot}.xml")
        except (OSError, ValueError, KeyError, TypeError, OverflowError, RuntimeError, struct.error):
            continue
        catalog["/App/" + bundle.relative_to(folder).as_posix()] = dict(description, slot=slot)
    if not catalog:
        return False
    runtime = root / "Runtime"
    (runtime / "CoreML.plist").write_bytes(plistlib.dumps(catalog))
    shutil.copyfile(library, runtime / library.name)
    return True
