# QuickDraw 3D for classic Mac programs (Executor 2000 + Quesa)

Pangea's games (Nanosaur, Bugdom) and other Mac OS 8/9 titles draw with QuickDraw 3D. This is its
re-implementation for Executor on QRX OS One 64: [Quesa](https://github.com/jwwalker/Quesa) (BSD-3, a
complete QuickDraw 3D API on OpenGL) as the engine, and a PowerPC bridge so that the programs' imports
from "QuickDraw™ 3D" land in Quesa.

| File | What |
| --- | --- |
| `needed-functions.txt` | the QD3D functions Nanosaur and Bugdom import (140; from `qrx-mactriage --imports`) |
| `q3protos.py` | prototypes of Quesa's API from its SDK headers |
| `gen_bridge.py` | writes `qrx_qd3d_generated.cpp`: one PowerPC entry per function (136 of 140) |
| `qrx_qd3d_rt.h`, `qrx_qd3d_deep.h` | handles for QD3D objects (32 bits for the guest, Quesa's pointers on the host); structs of words in place on a big-endian host, swapped on a little-endian one; TriMesh, Polygon, PolyLine, Line, Mipmap and pixmap draw contexts converted |
| `qrx_qd3d_manual.cpp` | the Mac draw context (a 32-bit GWorld Quesa renders into, copied into the window with CopyBits after `Q3View_EndRendering`), `Q3FSSpecStorage_New`, `Q3TriMesh_GetData/EmptyData`, `Q3MemoryStorage_GetBuffer`, `Q3Object_Dispose` (frees handles), RAVE stubs |

Regenerate: `python3 gen_bridge.py <quesa>/SDK/Includes/Quesa needed-functions.txt qrx_qd3d_generated.cpp`.

## On QRX OS One 64: a door to the host

The guest CPU is emulated, so QuickDraw 3D and RAVE run on the host (decided 2026-12-08), like OpenGL
through the GL door: board service 20 (`QEC64_HOST_QD3D`, reserved in `qrx_ec64_board.h`).

- Guest (Executor): every QD3D/RAVE PowerPC entry sends the function number and the raw arguments
  (r3-r10, f1-f13, the address of the caller's parameter area) plus Executor's Mac address map
  (`ROMlib_offsets[4]`, `ROMlib_sizes[4]`) in an argument block; `[3]` of the request is the function,
  `[4..5]` the block's address.
- Host (engine): the same bridge code (`qrx_qd3d_rt.h`, the generated entries, the struct converters) with
  Quesa; `rt::host()` turns Mac addresses into host pointers through the map and the guest RAM's base, the
  object handles live there, and Quesa draws straight into the GWorld's pixels in guest RAM.
- What only the Mac side can do stays in the guest: the GWorld and the CopyBits into the window after
  `Q3View_EndRendering`, reading FSSpec files, `NewPtr` for results Quesa allocates (sizes first, then fill).
- The Linux build of Executor calls the bridge in-process: the same code, testable without the board.

State (2026-12-08): the bridge compiles against Quesa's headers; Quesa as a library with an offscreen
OpenGL context (Mesa on Linux, the GL door on QRX OS One 64) is the next step, then Executor links both
(`qrx_register_qd3d()` from `qrx_register_ppc_libs()`).
