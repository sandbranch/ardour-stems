# Third-party components and their licences

Checked on 2026-12-13 against each project's own licence files.

## Code built into or shipped with the program

| Component | Use | Licence | Source |
|---|---|---|---|
| ardour-stems (this repository) | the program and the Ardour action | GPL-2.0-or-later | `LICENSE` |
| demucs.onnx (Sevag H.) | Demucs inference in C++, compiled in unmodified | MIT | `third_party/demucs.onnx/LICENSE`, github.com/sevagh/demucs.onnx |
| ONNX Runtime 1.30 (Microsoft) | runs the model; shipped privately in `lib/ardour-stems` unless the system package is used | MIT, with third-party parts under MIT, BSD and Apache-2.0 | its `LICENSE` and `ThirdPartyNotices.txt`, installed to `share/doc/ardour-stems/onnxruntime/` |
| Eigen 3.4 | matrix and FFT code, header-only, compiled in | MPL-2.0 (a few files BSD-3-Clause or LGPL-2.1+) | eigen.tuxfamily.org |
| libsndfile | reads and writes audio, linked from the system | LGPL-2.1-or-later | libsndfile.github.io/libsndfile |
| libsamplerate | resampling, linked from the system | BSD-2-Clause | libsndfile.github.io/libsamplerate |

ONNX Runtime contains Apache-2.0 code (for example abseil, flatbuffers and onnx).
Apache-2.0 cannot be combined with GPL-2.0-only code, so a binary that includes the
private ONNX Runtime is distributed under GPL-3.0, which "or later" allows.

## Used only to make the model, never shipped

`scripts/make-model.sh` runs Demucs (Alexandre Défossez and Meta, MIT,
github.com/adefossez/demucs) with PyTorch and ONNX Runtime's Python tools on your
own machine.

## The model weights

The separation itself is Demucs v4 (Rouard, Massa and Défossez, "Hybrid
Transformers for Music Source Separation", ICASSP 2023). Its pretrained weights
are not distributed here. The licence of those weights is stated by their author
as unclear: since 2026-10-26 the Demucs README says "The license of the weights
is not clear: MusDB contains some data that were only usable for research
purpose", and that the 6-source model, trained only on Meta's internal data,
likely falls under CC BY-NC. `htdemucs` was trained on MUSDB18-HQ plus 800 songs
from Meta. MUSDB18-HQ (Zenodo 10.5281/zenodo.3338373) is "provided for educational
purposes only".

`scripts/make-model.sh` therefore downloads the weights from Meta's own server
and converts them on your machine.
