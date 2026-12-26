"""Make the waifu2x CUNet model (nunif, MIT, nagadomi) safe for DirectML and write its half precision copy.

    python waifu2x_for_directml.py onnx_models/cunet/art/noise1_scale2x.onnx ../../externalLibs/imageUpscale

Source: https://github.com/nagadomi/nunif/releases/download/0.0.0/waifu2x_onnx_models_20250502.zip
        noise1_scale2x.onnx sha256 8676098939edfb0fc7d7a40839ec650ba9412229f703a9eb04d8ed521938f824
Needs: onnx 1.19.1, onnxruntime 1.24.4, onnxconverter-common, numpy
DirectML computes the four negative pads (crops) of the model wrongly, so they become slices.
"""
import pathlib
import sys

import numpy as np
import onnx
import onnxruntime as ort
from onnx import helper, numpy_helper
from onnxconverter_common import float16


def pad_values(model, names, size):
    probe = onnx.ModelProto()
    probe.CopyFrom(model)
    for name in names:
        probe.graph.output.append(helper.make_tensor_value_info(name, onnx.TensorProto.INT64, None))
    options = ort.SessionOptions()
    options.log_severity_level = 3
    options.graph_optimization_level = ort.GraphOptimizationLevel.ORT_DISABLE_ALL
    session = ort.InferenceSession(probe.SerializeToString(), options, providers=["CPUExecutionProvider"])
    return [list(map(int, v)) for v in session.run(names, {model.graph.input[0].name: np.zeros((1, 3, size, size), np.float32)})]


def convert(source, target):
    model = onnx.load(source)
    pads = [n for n in model.graph.node if n.op_type == "Pad"]
    values = pad_values(model, [n.input[1] for n in pads], 256)
    assert values == pad_values(model, [n.input[1] for n in pads], 320), "pads depend on the input size"
    for node, value in zip(pads, values):
        assert all(v <= 0 for v in value), value
        rank = len(value) // 2
        axes = [a for a in range(rank) if value[a] or value[a + rank]]

        def constant(suffix, data):
            model.graph.initializer.append(numpy_helper.from_array(np.array(data, np.int64), node.name + suffix))
            return node.name + suffix

        crop = helper.make_node(
            "Slice",
            [node.input[0], constant("/begin", [-value[a] for a in axes]),
             constant("/end", [value[a + rank] or 2**62 for a in axes]), constant("/axes", axes)],
            list(node.output), name=node.name + "_crop")
        index = list(model.graph.node).index(node)
        model.graph.node.remove(node)
        model.graph.node.insert(index, crop)
    # The nodes that computed the pads are no longer used.
    while True:
        used = {i for n in model.graph.node for i in n.input} | {o.name for o in model.graph.output}
        dead = [n for n in model.graph.node if not any(o in used for o in n.output)]
        if not dead:
            break
        for node in dead:
            model.graph.node.remove(node)
    for item in [i for i in model.graph.initializer if i.name not in used]:
        model.graph.initializer.remove(item)
    model.doc_string = "waifu2x CUNet art noise1 scale2x (nunif), Copyright (c) 2019-2023 nagadomi, MIT License. Negative pads replaced by slices."
    onnx.checker.check_model(model)
    onnx.save(model, target)
    print(target, "crops", values)


if __name__ == "__main__":
    folder = pathlib.Path(sys.argv[2])
    convert(sys.argv[1], str(folder / "waifu2x-cunet-x2.onnx"))
    half = float16.convert_float_to_float16(onnx.load(folder / "waifu2x-cunet-x2.onnx"), keep_io_types=True)
    onnx.save(half, folder / "waifu2x-cunet-x2-fp16.onnx")
