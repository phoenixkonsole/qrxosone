# PawCAD with the GUI in QRX OS One 64: BIM and Draft workbenches, a small model in the 3D view
import FreeCAD as App, FreeCADGui as Gui, Part
print("GUITEST: start")
Gui.activateWorkbench("BIMWorkbench")
print("GUITEST: workbench", Gui.activeWorkbench().name())
doc = App.newDocument("Haus")
import Arch, Draft
line = Draft.make_wire([App.Vector(0, 0, 0), App.Vector(4000, 0, 0), App.Vector(4000, 3000, 0),
                        App.Vector(0, 3000, 0)], closed=True)
wall = Arch.makeWall(line, width=200, height=2600)
box = doc.addObject("Part::Box", "Tisch"); box.Length = 1200; box.Width = 800; box.Height = 750
box.Placement.Base = App.Vector(1400, 1100, 0)
doc.recompute()
v = Gui.ActiveDocument.ActiveView
v.viewIsometric(); v.fitAll()
print("GUITEST: wall volume %.2f m3, objects %d" % (wall.Shape.Volume / 1e9, len(doc.Objects)))
print("GUITEST-OK")
