# PawCAD FEM import steps (diagnosis): each import printed before and after
import sys
print("STEP start", flush=True)
for name in ("FreeCAD", "Part", "Fem", "ObjectsFem", "femsolver.run", "subprocess", "_qrxproc"):
    print("STEP import", name, flush=True)
    try:
        __import__(name)
        print("STEP ok", name, flush=True)
    except BaseException as e:
        print("STEP failed", name, type(e).__name__, e, flush=True)
import subprocess
try:
    r = subprocess.run(["z88r"], capture_output=True, text=True)
    print("STEP z88r rc", r.returncode, len(r.stdout), len(r.stderr), flush=True)
except BaseException as e:
    print("STEP z88r failed", type(e).__name__, e, flush=True)
print("STEP end", flush=True)
