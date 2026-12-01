# NumPy in PawCAD (diagnosis): import and a few operations, each step printed
import sys, time
t0 = time.time()
print("NP start", flush=True)
for name in ("numpy._core._multiarray_umath", "numpy"):
    print("NP import", name, flush=True)
    try:
        __import__(name)
        print("NP ok", name, "%.1f s" % (time.time() - t0), flush=True)
    except BaseException as e:
        import traceback; traceback.print_exc(); print("NP failed", name, e, flush=True)
import numpy as np
a = np.arange(12.0).reshape(3, 4)
print("NP sum", a.sum(), "dot", float(a @ a.T).__class__ if False else (a @ a.T).trace(), flush=True)
print("NP linalg", np.linalg.det(np.array([[2.0, 1.0], [1.0, 3.0]])), flush=True)
print("NP fft", np.abs(np.fft.fft(np.ones(8)))[0], flush=True)
print("NP random", np.random.default_rng(1).integers(0, 100, 3), flush=True)
print("NPTEST-OK %.1f s" % (time.time() - t0), flush=True)
