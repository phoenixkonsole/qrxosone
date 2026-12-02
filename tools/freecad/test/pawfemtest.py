# PawCAD FEM in QRX OS One 64 without the GUI: a steel cantilever meshed with Netgen (in the program)
# (not "femtest.py": FreeCAD imports a .py argument as a module of that name, and FEM has a package femtest)
# and solved with Z88 (bin/z88r, started through subprocess -> _qrxproc -> SystemTags)
import os, sys, time, traceback
t0 = time.time()
ok = True
try:
    print("FEM step: imports", flush=True)
    import FreeCAD as App
    import ObjectsFem
    print("FEM step: " + 'doc = App.newDocument("Fem")', flush=True)
    doc = App.newDocument("Fem")
    print("FEM step: " + 'box = doc.addObject("Part::Box", "Beam")', flush=True)
    box = doc.addObject("Part::Box", "Beam")
    print("FEM step: " + 'box.Length = 200; box.Width = 20; box.Height = 20', flush=True)
    box.Length = 200; box.Width = 20; box.Height = 20
    print("FEM step: " + 'doc.recompute()', flush=True)
    doc.recompute()
    print("FEM step: " + 'analysis = ObjectsFem.makeAnalysis(doc, "Analysis")', flush=True)
    analysis = ObjectsFem.makeAnalysis(doc, "Analysis")
    print("FEM step: " + 'solver = ObjectsFem.makeSolverZ88(doc, "SolverZ88"); analysi', flush=True)
    solver = ObjectsFem.makeSolverZ88(doc, "SolverZ88"); analysis.addObject(solver)
    print("FEM step: " + 'mat = ObjectsFem.makeMaterialSolid(doc, "Steel")', flush=True)
    mat = ObjectsFem.makeMaterialSolid(doc, "Steel")
    print("FEM step: " + 'm = mat.Material', flush=True)
    m = mat.Material
    print("FEM step: " + 'm.update({"Name": "Steel", "YoungsModulus": "210000 MPa", "P', flush=True)
    m.update({"Name": "Steel", "YoungsModulus": "210000 MPa", "PoissonRatio": "0.30", "Density": "7900 kg/m^3"})
    print("FEM step: " + 'mat.Material = m; analysis.addObject(mat)', flush=True)
    mat.Material = m; analysis.addObject(mat)
    print("FEM step: " + 'fix = ObjectsFem.makeConstraintFixed(doc, "Fixed"); fix.Refe', flush=True)
    fix = ObjectsFem.makeConstraintFixed(doc, "Fixed"); fix.References = [(box, "Face1")]; analysis.addObject(fix)
    print("FEM step: " + 'force = ObjectsFem.makeConstraintForce(doc, "Force"); force.', flush=True)
    force = ObjectsFem.makeConstraintForce(doc, "Force"); force.References = [(box, "Face2")]
    print("FEM step: " + 'force.Force = "1000 N"; force.Direction = (box, ["Edge1"]); ', flush=True)
    force.Force = "1000 N"; force.Direction = (box, ["Edge1"]); force.Reversed = True; analysis.addObject(force)
    print("FEM step: " + 'mesh = ObjectsFem.makeMeshNetgenLegacy(doc, "Mesh"); mesh.Sh', flush=True)
    mesh = ObjectsFem.makeMeshNetgenLegacy(doc, "Mesh"); mesh.Shape = box
    print("FEM step: " + 'mesh.MaxSize = 10; mesh.SecondOrder = True; mesh.Fineness = ', flush=True)
    mesh.MaxSize = 10; mesh.SecondOrder = True; mesh.Fineness = "Moderate"; mesh.Optimize = True
    print("FEM step: " + 'analysis.addObject(mesh)', flush=True)
    analysis.addObject(mesh)
    print("FEM step: " + 'doc.recompute()', flush=True)
    doc.recompute()
    print("mesh: %d nodes, %d volumes (Netgen %.1f s)" % (mesh.FemMesh.NodeCount, mesh.FemMesh.VolumeCount, time.time() - t0), flush=True)
    print("FEM step: " + 'import subprocess', flush=True)
    import subprocess
    print("FEM step: " + 'r = subprocess.run(["z88r", "-h"], capture_output=True, text', flush=True)
    r = subprocess.run(["z88r", "-h"], capture_output=True, text=True)
    print("subprocess z88r: return code %d, %d bytes of output" % (r.returncode, len(r.stdout) + len(r.stderr)), flush=True)
    print("FEM step: " + 't1 = time.time()', flush=True)
    t1 = time.time()
    print("FEM step: " + 'from femsolver.run import run_fem_solver', flush=True)
    from femsolver.run import run_fem_solver
    print("FEM step: " + 'work = "/T/pawcad-fem"; os.makedirs(work, exist_ok=True)', flush=True)
    work = "/T/pawcad-fem"; os.makedirs(work, exist_ok=True)
    print("FEM step: " + 'run_fem_solver(solver, work)', flush=True)
    run_fem_solver(solver, work)
    print("FEM step: " + 'res = [o for o in analysis.Group if o.isDerivedFrom("Fem::Fe', flush=True)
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
    print("FEM step: " + 'traceback.print_exc()', flush=True)
    traceback.print_exc()
print("time %.1f s" % (time.time() - t0), flush=True)
print("FEMTEST-OK" if ok else "FEMTEST-FAILED", flush=True)
