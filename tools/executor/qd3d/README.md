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
| `qrx_qd3d_quesa.cpp` | the bridge's hand-written parts on the Quesa side: handle table, attribute values (shader handles), `Q3GetVersion` = 1.6, transform arrays with strides, `qrx.TriMeshData*`, `qrx.MemoryStorage*`, RAVE state (`qrx.Rave*`: texture filter etc.) |
| `qrx_qd3d_door.h` | service 20 request block (48 words): LOOKUP a name → id, CALL id with r3-r10, f1-f13, sp and Executor's region table |
| `qrx_qd3d_host.cpp` | engine side of the door: one worker thread with Quesa, Mac addresses → guest RAM through the region table, bad addresses fail the call |
| `test_door.cpp` | plays the guest on the host: draw context, clear colour, triangle, padding, TriMesh data — PASS |
| `qrx_qd3d_executor.cpp` | Executor side (`QRX_QD3D_DOOR` = through the board, `QRX_QD3D_INPROCESS` = Linux): the Mac draw context (a 32-bit GWorld Quesa renders into, copied into the window with CopyBits after `Q3View_EndRendering`), `Q3FSSpecStorage_New`, `Q3TriMesh_GetData/EmptyData`, `Q3MemoryStorage_GetBuffer`, `Q3Object_Dispose` (frees handles), a RAVE wrapper (`Q3InteractiveRenderer_GetRAVEDrawContexts` gives a TQADrawContext 1.6 whose state calls go to the bridge), an accelerator lib without engines, Gestalt `qd3d`/`q3v ` |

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

State (2026-12-08): Nanosaur runs to its textured 3D title screen on the Linux Executor (in-process
bridge on Quesa with Mesa EGL). The door is service 20 of the 68100EC64 board: configure the engine with
`-DQRX_QUESA_DIR=<patched Quesa tree>` (builds Quesa, the bridge and `qrx_qd3d_door_tests`, which passes;
the board then reports `QEC64_FEATURE_QD3D`). Executor for AROS is built with `QRX_QD3D_DOOR`.

Fixes found with Nanosaur (2026-12-08):
- Quesa (`tools/qd3d/patches/0002-quesa-3dmf-end-of-data.patch`): a 3DMF file ends before its table of
  contents (the TOC's 8-byte header was not subtracted) and at a zero object type (files rewritten in place
  shorter than before keep stale bytes; QuickDraw 3D stopped there too).
- Memory storages behave as in QuickDraw 3D: `SetBuffer` copies into a storage made by
  `Q3MemoryStorage_New`, and switches only a `NewBuffer` storage to the program's buffer (Quesa always
  switches; Nanosaur fills every terrain texture from one scratch buffer). `GetBuffer` on a `NewBuffer`
  storage returns the program's own buffer.
- Debug switches of the Mac side: `EXECUTOR_QD3D_TRACE` (every call), `EXECUTOR_QD3D_DEBUG` (draw contexts,
  files), `EXECUTOR_QD3D_TMDEBUG` (TriMesh_Submit data), `EXECUTOR_QD3D_CULLDEBUG` (camera matrices, fog,
  To4DTransformArray).

- TriMesh triangles face the way their vertex normals say: QuickDraw 3D judged backfacing by the normals,
  Quesa (OpenGL) by the winding; Nanosaur's flat terrain supertiles have one triangle wound each way, and
  with backfacing "remove" half of each was missing. The bridge turns triangles whose winding disagrees
  with their normals (`orientByNormals` in `qrx_qd3d_deep.h`).
