#!/usr/bin/env python
"""Export htdemucs to ONNX with no weights in it.

The weights stay in the Demucs author's own safetensors file, which the
program reads at run time (ardour-stems --weights FILE). Every weight in the
graph becomes "external data": a byte range in that file, stored there as
16-bit floats and cast to 32-bit floats in the graph. So the .onnx made here
holds only the structure (from Demucs's MIT code) and is ours to ship.

Run it with the conversion env from make-model.sh:
  build/model-env/bin/python scripts/make-weightless-model.py SAFETENSORS OUT.onnx [--six-source]

SAFETENSORS is the author's file for the same model, used to check every
tensor's name, shape and value and to note its byte offset:
  htdemucs:     huggingface.co/adefossez/HTDemucs     955717e8.safetensors
  htdemucs_6s:  huggingface.co/adefossez/HTDemucs-6s  5c90dfd2.safetensors
"""
import argparse
import hashlib
import json
import struct
import tempfile
from pathlib import Path

import numpy as np
import onnx
import torch
from onnx import TensorProto, helper, numpy_helper
from torch.nn import functional as F
from demucs.htdemucs import HTDemucs, standalone_magnitude, standalone_spec
from demucs.pretrained import get_model

# The program registers the weights it is given under this name.
WEIGHTS_NAME = "weights.safetensors"

# Where the author publishes each model's weights, pinned to a commit.
SOURCES = {
    "htdemucs": ("adefossez/HTDemucs", "cbc8a9b1a87023b7fd74e7b3412e6321c0eab003"),
    "htdemucs_6s": ("adefossez/HTDemucs-6s", "3c5ee475be622df764938de97e4281a7b07ffa58"),
}

p = argparse.ArgumentParser(description=__doc__.split("\n")[0])
p.add_argument("safetensors")
p.add_argument("out")
p.add_argument("--six-source", action="store_true")
args = p.parse_args()

model_name = "htdemucs_6s" if args.six_source else "htdemucs"
bag = get_model(model_name)
model = bag if isinstance(bag, HTDemucs) else bag.models[0]
model.eval()

# Same input shape as demucs.onnx's converter.
x = torch.randn(1, 2, 343980)
x = F.pad(x, (0, int(model.segment * model.samplerate) - x.shape[-1]))
inputs = (x, standalone_magnitude(standalone_spec(x)))

# No constant folding: with it, the exporter merges 206 of the 533 weights
# into other tensors and they no longer match the file by name.
with tempfile.TemporaryDirectory() as tmp:
    full = Path(tmp) / "full.onnx"
    torch.onnx.export(model, inputs, full, dynamo=False, export_params=True,
                      opset_version=17, do_constant_folding=False,
                      input_names=["input"], output_names=["output"])
    m = onnx.load(full)

with open(args.safetensors, "rb") as f:
    n = struct.unpack("<Q", f.read(8))[0]
    header_bytes = f.read(n)
    header = json.loads(header_bytes)
    data_start = 8 + n
    raw = f.read()

state = model.state_dict()
inits = list(m.graph.initializer)
if sorted(t.name for t in inits) != sorted(state):
    raise SystemExit("the graph's weights are not exactly the model's state tensors")

casts = []
for t in inits:
    name = t.name
    h = header.get(name)
    if h is None or h["dtype"] != "F16" or list(t.dims) != h["shape"] or t.data_type != TensorProto.FLOAT:
        raise SystemExit(f"{name}: not a float tensor of the same shape in the file, stored as F16")
    a, b = h["data_offsets"]
    stored = np.frombuffer(raw[a:b], dtype="<f2").reshape(h["shape"]).astype(np.float32)
    if not np.array_equal(stored, numpy_helper.to_array(t)):
        raise SystemExit(f"{name}: the file's values differ from the loaded model's")
    t.name = name + "__f16"
    t.data_type = TensorProto.FLOAT16
    t.ClearField("raw_data")
    t.ClearField("float_data")
    t.data_location = TensorProto.EXTERNAL
    for k, v in (("location", WEIGHTS_NAME), ("offset", str(data_start + a)), ("length", str(b - a))):
        e = t.external_data.add()
        e.key, e.value = k, v
    casts.append(helper.make_node("Cast", [t.name], [name], to=TensorProto.FLOAT, name="cast_" + name))

nodes = list(m.graph.node)
del m.graph.node[:]
m.graph.node.extend(casts + nodes)
# The program compares these with the weights file it is given, so a file
# for another model is refused instead of loading as nonsense.
for k, v in (("weights_size", str(data_start + len(raw))), ("weights_header", header_bytes.decode("utf-8"))):
    e = m.metadata_props.add()
    e.key, e.value = k, v
onnx.save(m, args.out)

# The sidecar the program and the Ardour action read to fetch and check the weights.
repo, commit = SOURCES[model_name]
weights_file = Path(args.safetensors).name
sha = hashlib.sha256(Path(args.safetensors).read_bytes()).hexdigest()
sidecar = Path(args.out).with_suffix(".weights")
sidecar.write_text(
    f"# The weights for {Path(args.out).name}: the Demucs author's own file, which\n"
    f"# ardour-stems downloads on first use (it is not distributed with ardour-stems).\n"
    f"file={weights_file}\n"
    f"size={data_start + len(raw)}\n"
    f"sha256={sha}\n"
    f"url=https://huggingface.co/{repo}/resolve/{commit}/{weights_file}\n"
    f"page=huggingface.co/{repo}\n")
print(f"{args.out}: {len(inits)} weights, all read from {WEIGHTS_NAME}; sources in {sidecar}")
