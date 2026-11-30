# PawCAD FEM in QRX OS One 64 without the GUI: a steel cantilever meshed with Netgen (in the program)
# and solved with Z88 (bin/z88r, started through subprocess -> _qrxproc -> SystemTags)
import os, sys, time, traceback
t0 = time.time()
import FreeCAD as App
import ObjectsFem
ok = True
try:
    doc = App.newDocument("Fem")
    box = doc.addObject("Part::Box", "Beam")
    box.Length = 200; box.Width = 20; box.Height = 20
    doc.recompute()
    analysis = ObjectsFem.makeAnalysis(doc, "Analysis")
    solver = ObjectsFem.makeSolverZ88(doc, "SolverZ88"); analysis.addObject(solver)
    mat = ObjectsFem.makeMaterialSolid(doc, "Steel")
    m = mat.Material
    m.update({"Name": "Steel", "YoungsModulus": "210000 MPa", "PoissonRatio": "0.30", "Density": "7900 kg/m^3"})
    mat.Material = m; analysis.addObject(mat)
    fix = ObjectsFem.makeConstraintFixed(doc, "Fixed"); fix.References = [(box, "Face1")]; analysis.addObject(fix)
    force = ObjectsFem.makeConstraintForce(doc, "Force"); force.References = [(box, "Face2")]
    force.Force = "1000 N"; force.Direction = (box, ["Edge1"]); force.Reversed = True; analysis.addObject(force)
    mesh = ObjectsFem.makeMeshNetgenLegacy(doc, "Mesh"); mesh.Shape = box
    mesh.MaxSize = 10; mesh.SecondOrder = True; mesh.Fineness = "Moderate"; mesh.Optimize = True
    analysis.addObject(mesh)
    doc.recompute()
    print("mesh: %d nodes, %d volumes (Netgen %.1f s)" % (mesh.FemMesh.NodeCount, mesh.FemMesh.VolumeCount, time.time() - t0), flush=True)
    import subprocess
    r = subprocess.run(["z88r", "-h"], capture_output=True, text=True)
    print("subprocess z88r: return code %d, %d bytes of output" % (r.returncode, len(r.stdout) + len(r.stderr)), flush=True)
    t1 = time.time()
    from femsolver.run import run_fem_solver
    work = "/T/pawcad-fem"; os.makedirs(work, exist_ok=True)
    run_fem_solver(solver, work)
    res = [o for o in analysis.Group if o.isDerivedFrom("Fem::FemResultObject")]
    print("results:", len(res), "(Z88 %.1f s)" % (time.time() - t1), flush=True)
    if res:
        d = max(res[0].DisplacementLengths)
        # beam theory: F L^3 / (3 E I), I = b h^3 / 12 -> 1000*200^3/(3*210000*13333.3) = 0.952 mm
        print("max displacement %.4f mm (beam theory 0.952 mm)" % d, flush=True)
        ok = 0.7 < d < 1.2
    else:
        ok = False
except Exception:
    ok = False
    traceback.print_exc()
print("time %.1f s" % (time.time() - t0), flush=True)
print("FEMTEST-OK" if ok else "FEMTEST-FAILED", flush=True)
