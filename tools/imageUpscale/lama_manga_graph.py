"""python lama_manga_graph.py lama-manga-b55497aa.onnx lama-manga-graph.onnx [--device 0 1]

Python 3.12, onnx==1.24.0, onnxruntime-directml==1.24.4, numpy==2.5.5
"""
import argparse
import hashlib
from pathlib import Path
import shutil
from tempfile import TemporaryDirectory

import numpy as np
import onnx
from onnx import helper, numpy_helper
import onnxruntime as ort

SHA256 = "4512adab295ee5a5e02ccd1bdf8d45dccbac88309d9cff1532ffd5de876f02a4"
LOCATION = "lama-manga.onnx"


def options():
    opt = ort.SessionOptions()
    opt.intra_op_num_threads = 8
    opt.log_severity_level = 3
    opt.add_free_dimension_override_by_name("batch", 1)
    return opt


def weights(data):
    if hashlib.sha256(data).hexdigest() != SHA256:
        raise ValueError("원본 SHA-256 불일치")
    # 같은 값의 가중치가 여럿이다. 이름까지 포함한 TensorProto 전체를 직렬화 순서대로 찾는다.
    offsets = {}
    start = 0
    for tensor in onnx.load_model_from_string(data).graph.initializer:
        record = tensor.SerializeToString()
        start = data.index(record, start) + len(record)
        if not tensor.raw_data or not record.endswith(tensor.raw_data):
            raise ValueError(tensor.name)
        offsets[tensor.name] = (start - len(tensor.raw_data), len(tensor.raw_data))
    return offsets


def rewrite(graph, data, offsets):
    init = {t.name: t for t in graph.initializer}
    for name, shape in [("flat", [-1, 64]), ("restore", [1, 192, 33, 64, 1])]:
        init[name] = numpy_helper.from_array(np.array(shape, np.int64), name)
    nodes = []
    count = 0
    for node in graph.node:
        if node.op_type != "MatMul" or node.input[0] not in init:
            nodes.append(node)
            continue
        # DirectML 이 5차원 곱을 받아들이지 않아 각 열을 행으로 놓고 전치한 상수를 오른쪽에 곱한다.
        w, x = node.input
        y = node.output[0]
        if list(init[w].dims) != [64, 64] or w in offsets:
            raise ValueError(w)
        init[w+"_T"] = numpy_helper.from_array(numpy_helper.to_array(init[w]).T.copy(), w+"_T")
        nodes.extend([helper.make_node("Reshape", [x, "flat"], [y+"_rows"]),
                      helper.make_node("MatMul", [y+"_rows", w+"_T"], [y+"_product"]),
                      helper.make_node("Reshape", [y+"_product", "restore"], [y])])
        count += 1
    if count != 144:
        raise ValueError(count)

    # 반복되는 푸리에 계수와 모양 상수는 한 벌만 둔다. ORT 의 초기값 순서에는 의존하지 않는다.
    used = {x for n in nodes for x in n.input}
    constants, names, tensors = {}, {}, []
    for name in sorted(used.intersection(init)):
        t = init[name]
        if name in offsets:
            pos, size = offsets[name]
            if data[pos:pos+size] != t.raw_data:
                raise ValueError(name)
            onnx.external_data_helper.set_external_data(t, LOCATION, offset=pos, length=size)
            t.ClearField("raw_data")
        else:
            t.ClearField("name")
            key = t.SerializeToString()
            if key in constants:
                names[name] = constants[key]
                continue
            t.name = names[name] = constants[key] = f"c{len(constants)}"
        tensors.append(t)
    for node in nodes:
        node.ClearField("name")
        for i, name in enumerate(node.input):
            node.input[i] = names.get(name, name)
        for i, name in enumerate(node.output):
            if name and name != "output":
                names[name] = node.output[i] = f"v{len(names)}"
    graph.ClearField("node")
    graph.ClearField("initializer")
    graph.ClearField("value_info")
    graph.node.extend(nodes)
    graph.initializer.extend(tensors)


def verify(path, data, offsets):
    graph = onnx.load(path, load_external_data=False).graph
    found = {}
    for t in graph.initializer:
        if t.data_location != onnx.TensorProto.EXTERNAL:
            continue
        fields = {p.key: p.value for p in t.external_data}
        pos, size = int(fields["offset"]), int(fields["length"])
        if fields["location"] != LOCATION or len(data[pos:pos+size]) != size:
            raise ValueError(t.name)
        found[t.name] = (pos, size)
    if found != offsets:
        raise ValueError("외부 가중치 누락 또는 위치 불일치")
    onnx.checker.check_model(str(path))
    print(len(found), "weights,", sum(n for _, n in found.values()), "bytes,", path.stat().st_size, "graph bytes")


def predict(path, device):
    opt = options()
    providers = ["CPUExecutionProvider"]
    if device is not None:
        opt.enable_mem_pattern = False
        providers.insert(0, ("DmlExecutionProvider", {"device_id": device}))
    session = ort.InferenceSession(str(path), opt, providers=providers)
    if device is not None and session.get_providers()[0] != "DmlExecutionProvider":
        raise RuntimeError("DirectML 초기화 실패")
    session.disable_fallback()
    y, x = np.indices((512, 512))
    image = np.stack([x % 256, y % 256, ((x+y) % 10 < 5)*255])[None].astype(np.float32)/255
    mask = np.zeros((1, 1, 512, 512), np.float32)
    mask[:, :, 210:275, 100:411] = 1
    result = session.run(None, {"image": image, "mask": mask})[0]*255
    if result.shape != image.shape or not np.isfinite(result).all():
        raise ValueError("출력 오류")
    return result


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("source", type=Path)
    parser.add_argument("graph", type=Path)
    parser.add_argument("--device", type=int, nargs="*", default=[0])
    args = parser.parse_args()
    data = args.source.read_bytes()
    offsets = weights(data)
    with TemporaryDirectory() as folder:
        source = Path(folder)/LOCATION
        source.write_bytes(data)
        path = Path(folder)/"graph.onnx"
        opt = options()
        opt.graph_optimization_level = ort.GraphOptimizationLevel.ORT_ENABLE_BASIC
        opt.optimized_model_filepath = str(path)
        ort.InferenceSession(str(source), opt, providers=["CPUExecutionProvider"])
        model = onnx.load(path)
        rewrite(model.graph, data, offsets)
        onnx.save(model, path)
        verify(path, data, offsets)
        ref = predict(source, None)
        for device in [None, *args.device]:
            diff = np.abs(ref - predict(path, device)).max()
            print("CPU" if device is None else f"DML {device}", "max difference", diff, flush=True)
            if diff > .01:
                raise ValueError(diff)
        shutil.copyfile(path, args.graph)


if __name__ == "__main__":
    main()
