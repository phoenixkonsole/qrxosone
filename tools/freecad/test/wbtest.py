# PawCAD's Python workbenches without the GUI in QRX OS One 64: PySide6, Draft, BIM, CAM, MeshPart
import sys, time, traceback
t0 = time.time()
ok = True
def step(name, f):
    global ok
    try:
        print(name + ": " + str(f()))
    except Exception:
        ok = False
        print(name + ": FAILED")
        traceback.print_exc()
import FreeCAD as App
import Part
def pyside():
    from PySide6 import QtCore
    from PySide import QtGui
    import PySide6
    return "PySide6 %s, Qt %s, QtGui %s, modules %s" % (PySide6.__version__, QtCore.qVersion(),
        hasattr(QtGui, "QWidget"), ",".join(PySide6.__all__))
step("PySide", pyside)
doc = App.newDocument("Wb")
def draft():
    import Draft
    w = Draft.make_wire([App.Vector(0, 0, 0), App.Vector(100, 0, 0), App.Vector(100, 50, 0)], closed=True)
    r = Draft.make_rectangle(40, 20)
    a = Draft.make_ortho_array(r, App.Vector(50, 0, 0), App.Vector(0, 30, 0), App.Vector(0, 0, 0), 3, 2, 1)
    doc.recompute()
    return "wire length %.3f, array of %d faces, area %.1f" % (w.Shape.Length, len(a.Shape.Faces), a.Shape.Area)
step("Draft", draft)
def bim():
    import Arch
    base = Part.makeLine(App.Vector(0, 0, 0), App.Vector(4000, 0, 0))
    line = doc.addObject("Part::Feature", "Line"); line.Shape = Part.Wire([base])
    wall = Arch.makeWall(line, width=200, height=3000)
    doc.recompute()
    return "wall volume %.3f m3" % (wall.Shape.Volume / 1e9)
step("BIM", bim)
def cam():
    import Path
    cmds = [Path.Command("G0", {"X": 0, "Y": 0, "Z": 5}), Path.Command("G1", {"X": 10, "Y": 0, "Z": -1, "F": 300}),
            Path.Command("G2", {"X": 20, "Y": 0, "I": 5, "J": 0})]
    p = Path.Path(cmds)
    area = Path.Area()
    area.add(Part.Face(Part.makePolygon([App.Vector(0, 0, 0), App.Vector(50, 0, 0), App.Vector(50, 30, 0),
                                        App.Vector(0, 30, 0), App.Vector(0, 0, 0)])))
    area.setParams(Offset=-3)
    off = area.getShape()
    return "%d G-code lines, path length %.3f, offset area %.3f" % (len(p.toGCode().splitlines()), p.Length, Part.Face(off.Wires[0]).Area)
step("CAM", cam)
def meshpart():
    import MeshPart
    m = MeshPart.meshFromShape(Shape=Part.makeSphere(10), LinearDeflection=0.5)
    return "sphere mesh %d facets, volume %.1f" % (m.CountFacets, m.Volume)
step("MeshPart", meshpart)
print("time %.1f s" % (time.time() - t0))
print("WBTEST-OK" if ok else "WBTEST-FAILED")
