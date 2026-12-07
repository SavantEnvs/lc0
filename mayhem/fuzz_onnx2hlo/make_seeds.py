#!/usr/bin/env python3
"""Writes the fuzz_onnx2hlo seed models (ONNX ModelProto, hand-encoded; no onnx package needed).

Usage: python3 make_seeds.py OUTDIR. Each seed is a small graph over ops that
src/neural/xla/onnx2hlo.cc converts, so the fuzzer starts past the op dispatch.
"""
import struct
import sys
from pathlib import Path

FLOAT, INT64 = 1, 7


def varint(n):
    out = bytearray()
    n &= (1 << 64) - 1
    while True:
        b = n & 0x7F
        n >>= 7
        if n:
            out.append(b | 0x80)
        else:
            out.append(b)
            return bytes(out)


def key(field, wt):
    return varint((field << 3) | wt)


def ld(field, payload):
    if isinstance(payload, str):
        payload = payload.encode()
    return key(field, 2) + varint(len(payload)) + payload


def vi(field, n):
    return key(field, 0) + varint(n)


def f32(field, x):
    return key(field, 5) + struct.pack("<f", x)


def value_info(name, dims, elem=FLOAT):
    shape = b"".join(ld(1, ld(2, "batch") if d == "batch" else vi(1, d)) for d in dims)
    tensor = vi(1, elem) + ld(2, shape)
    return ld(1, name) + ld(2, ld(1, tensor))


def tensor(name, dims, values, elem=FLOAT):
    out = b"".join(vi(1, d) for d in dims) + vi(2, elem) + ld(8, name)
    fmt = "<%d%s" % (len(values), "f" if elem == FLOAT else "q")
    return out + ld(9, struct.pack(fmt, *values))


def attr_ints(name, vals):
    return ld(1, name) + b"".join(vi(8, v) for v in vals) + vi(20, 7)


def attr_int(name, v):
    return ld(1, name) + vi(3, v) + vi(20, 2)


def attr_float(name, v):
    return ld(1, name) + f32(2, v) + vi(20, 1)


def node(op, inputs, outputs, attrs=()):
    out = b"".join(ld(1, i) for i in inputs) + b"".join(ld(2, o) for o in outputs)
    out += ld(3, op.lower() + "_" + outputs[0]) + ld(4, op)
    return out + b"".join(ld(5, a) for a in attrs)


def model(nodes, inputs, outputs, inits=(), opset=17):
    graph = b"".join(ld(1, n) for n in nodes) + ld(2, "g")
    graph += b"".join(ld(5, t) for t in inits)
    graph += b"".join(ld(11, v) for v in inputs) + b"".join(ld(12, v) for v in outputs)
    opset_id = ld(1, "") + vi(2, opset)
    return vi(1, 8) + ld(2, "lc0-seed") + ld(7, graph) + ld(8, opset_id)


def ramp(n, scale=0.1):
    return [((i * 7) % 11 - 5) * scale for i in range(n)]


SEEDS = {
    "mlp.onnx": model(
        [
            node("MatMul", ["x", "w"], ["mm"]),
            node("Add", ["mm", "b"], ["a"]),
            node("Relu", ["a"], ["r"]),
            node("Softmax", ["r"], ["y"], [attr_int("axis", 1)]),
        ],
        [value_info("x", ["batch", 8])],
        [value_info("y", ["batch", 4])],
        [tensor("w", [8, 4], ramp(32)), tensor("b", [4], ramp(4))],
    ),
    "conv.onnx": model(
        [
            node(
                "Conv",
                ["x", "k", "kb"],
                ["c"],
                [attr_ints("pads", [1, 1, 1, 1]), attr_ints("kernel_shape", [3, 3])],
            ),
            node("Sigmoid", ["c"], ["s"]),
            node("Mul", ["c", "s"], ["sw"]),
            node("GlobalAveragePool", ["sw"], ["gp"]),
            node("Reshape", ["gp", "shp"], ["y"]),
        ],
        [value_info("x", ["batch", 2, 8, 8])],
        [value_info("y", ["batch", 3])],
        [
            tensor("k", [3, 2, 3, 3], ramp(54)),
            tensor("kb", [3], ramp(3)),
            tensor("shp", [2], [-1, 3], INT64),
        ],
    ),
    "layernorm.onnx": model(
        [
            node("Transpose", ["x"], ["t"], [attr_ints("perm", [0, 2, 1])]),
            node("LayerNormalization", ["t", "g", "bt"], ["ln"], [attr_int("axis", -1), attr_float("epsilon", 1e-5)]),
            node("ReduceMean", ["ln"], ["rm"], [attr_ints("axes", [2]), attr_int("keepdims", 1)]),
            node("Sub", ["ln", "rm"], ["d"]),
            node("Mul", ["d", "d"], ["sq"]),
            node("Sqrt", ["sq"], ["rt"]),
            node("Tanh", ["rt"], ["y"]),
        ],
        [value_info("x", ["batch", 4, 6])],
        [value_info("y", ["batch", 6, 4])],
        [tensor("g", [4], [1.0, 0.5, 2.0, 1.5]), tensor("bt", [4], ramp(4))],
    ),
    "split_concat.onnx": model(
        [
            node("Split", ["x", "sp"], ["s0", "s1"], [attr_int("axis", 1)]),
            node("Exp", ["s0"], ["e"]),
            node("Elu", ["s1"], ["el"], [attr_float("alpha", 1.0)]),
            node("Concat", ["e", "el"], ["cc"], [attr_int("axis", 1)]),
            node("Mish", ["cc"], ["m"]),
            node("Unsqueeze", ["m", "ax"], ["u"]),
            node("Squeeze", ["u", "ax"], ["y"]),
        ],
        [value_info("x", ["batch", 6])],
        [value_info("y", ["batch", 6])],
        [tensor("sp", [2], [2, 4], INT64), tensor("ax", [1], [2], INT64)],
    ),
    "const_fold.onnx": model(
        [
            node("Shape", ["x"], ["shape"]),
            node("Gather", ["shape", "i1"], ["n"], [attr_int("axis", 0)]),
            node("Slice", ["shape", "st", "en"], ["sl"]),
            node("Cast", ["n"], ["nf"], [attr_int("to", FLOAT)]),
            node("Greater", ["x", "zero"], ["gt"]),
            node("Where", ["gt", "x", "zero"], ["wh"]),
            node("Div", ["wh", "nf"], ["dv"]),
            node("Max", ["dv", "zero"], ["y"]),
        ],
        [value_info("x", ["batch", 5])],
        [value_info("y", ["batch", 5]), value_info("sl", [1], INT64)],
        [
            tensor("i1", [1], [1], INT64),
            tensor("st", [1], [1], INT64),
            tensor("en", [1], [2], INT64),
            tensor("zero", [1], [0.0]),
        ],
    ),
    "batchnorm.onnx": model(
        [
            node(
                "BatchNormalization",
                ["x", "sc", "bi", "mean", "var"],
                ["bn"],
                [attr_float("epsilon", 1e-5)],
            ),
            node("Selu", ["bn"], ["se"]),
            node("Softplus", ["se"], ["spl"]),
            node("Reciprocal", ["spl"], ["rc"]),
            node("ReduceSumSquare", ["rc"], ["y"], [attr_ints("axes", [1]), attr_int("keepdims", 0)]),
        ],
        [value_info("x", ["batch", 3, 2])],
        [value_info("y", ["batch", 2])],
        [
            tensor("sc", [3], [1.0, 2.0, 0.5]),
            tensor("bi", [3], ramp(3)),
            tensor("mean", [3], ramp(3, 0.01)),
            tensor("var", [3], [1.0, 1.0, 2.0]),
        ],
        opset=13,
    ),
}


def main():
    out = Path(sys.argv[1])
    out.mkdir(parents=True, exist_ok=True)
    for name, data in SEEDS.items():
        (out / name).write_bytes(data)


if __name__ == "__main__":
    main()
