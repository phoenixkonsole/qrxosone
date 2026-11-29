# PawCAD without the GUI in QRX OS One 64: OpenCASCADE modelling, a parametric document, export
import sys, time
t0 = time.time()
import FreeCAD as App
import Part
print("FreeCAD", ".".join(App.Version()[:3]), "Python", sys.version.split()[0], "platform", sys.platform)
box = Part.makeBox(40, 30, 20)
cyl = Part.makeCylinder(8, 30, App.Vector(20, 15, -5))
body = box.cut(cyl).makeFillet(2, box.cut(cyl).Edges[:4])
print("cut+fillet: volume %.3f area %.3f faces %d" % (body.Volume, body.Area, len(body.Faces)))
doc = App.newDocument("Test")
f = doc.addObject("Part::Feature", "Body"); f.Shape = body
s = doc.addObject("Part::Sphere", "Sphere"); s.Radius = 12
doc.recompute()
print("sphere: volume %.3f" % s.Shape.Volume)
Part.export([f], "/T/pawcad-test.step")
Part.export([f], "/T/pawcad-test.brep") if hasattr(Part, "export") else None
doc.saveAs("/T/pawcad-test.FCStd")
back = Part.read("/T/pawcad-test.step")
print("STEP read back: volume %.3f" % back.Volume)
mesh = body.tessellate(0.1)
print("tessellate: %d points %d triangles" % (len(mesh[0]), len(mesh[1])))
print("time %.1f s" % (time.time() - t0))
print("FCTEST-OK")
