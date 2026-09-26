#!/usr/bin/env bash
# Build the Demucs v4 ONNX Runtime model (htdemucs.ort) from Meta's official
# PyTorch weights, using demucs.onnx's converter. Needs uv and network access;
# the Python environment lives in build/model-env and is only used here.
#
#   scripts/make-model.sh            -> build/models/htdemucs.ort
#   scripts/make-model.sh --six-source  (drums, bass, other, vocals, guitar, piano)
set -euo pipefail
cd "$(dirname "$0")/.."
UP=third_party/demucs.onnx
ENV=build/model-env
OUT=build/models
[ -f "$UP/scripts/convert-pth-to-onnx.py" ] || git submodule update --init third_party/demucs.onnx

# Reuse the conversion env on later runs (e.g. a second model).
if [ ! -x "$ENV/bin/python" ]; then
  uv venv -q --python 3.12 "$ENV"
  uv pip install -q --python "$ENV/bin/python" torch torchaudio --index-url https://download.pytorch.org/whl/cpu
  # onnxscript: current torch's ONNX exporter needs it; demucs.onnx's requirements predate that.
  uv pip install -q --python "$ENV/bin/python" numpy -e "$UP/demucs-for-onnx" onnxruntime onnx onnxscript
  # The vendored demucs pulls torchaudio from PyPI, which does not match the CPU torch; put it back.
  uv pip install -q --python "$ENV/bin/python" --reinstall torchaudio --index-url https://download.pytorch.org/whl/cpu
fi

mkdir -p "$OUT"
"$ENV/bin/python" "$UP/scripts/convert-pth-to-onnx.py" "$OUT" "$@"
"$ENV/bin/python" -m onnxruntime.tools.convert_onnx_models_to_ort "$OUT" --enable_type_reduction
ls -la "$OUT"/*.ort
