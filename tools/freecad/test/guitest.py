# PawCAD with the GUI in QRX OS One 64: BIM and Draft workbenches, a small model in the 3D view
import sys
import FreeCAD as App, FreeCADGui as Gui, Part
def say(text):   # print goes to the Report view in the GUI; this goes to the log too
    print(text)
    if sys.__stdout__:
        sys.__stdout__.write(text + "\n"); sys.__stdout__.flush()
say("GUITEST: start")
# the BIM welcome screen (first start) is modal and would stop the script
App.ParamGet("User parameter:BaseApp/Preferences/Mod/BIM").SetBool("FirstTime", False)
Gui.activateWorkbench("BIMWorkbench")
say("GUITEST: workbench " + Gui.activeWorkbench().name())
doc = App.newDocument("Haus")
import Arch, Draft
line = Draft.make_wire([App.Vector(0, 0, 0), App.Vector(4000, 0, 0), App.Vector(4000, 3000, 0),
                        App.Vector(0, 3000, 0)], closed=True, face=False)  # no face: else the wall fills the floor
wall = Arch.makeWall(line, width=200, height=2600); wall.Align = "Center"
box = doc.addObject("Part::Box", "Tisch"); box.Length = 1200; box.Width = 800; box.Height = 750
box.Placement.Base = App.Vector(1400, 1100, 0)
doc.recompute()
# the Start page closed, so that the 3D view is what shows (and is in the screenshot)
from PySide6 import QtWidgets
mdi = Gui.getMainWindow().findChild(QtWidgets.QMdiArea)
for sw in mdi.subWindowList():
    if sw.windowTitle().startswith("Start"):
        sw.close()
v = Gui.ActiveDocument.ActiveView
v.viewIsometric(); v.fitAll()
say("GUITEST: wall volume %.2f m3, objects %d" % (wall.Shape.Volume / 1e9, len(doc.Objects)))
vol = wall.Shape.Volume / 1e9
assert abs(vol - 7.28) < 0.01, vol   # (4.2 x 3.2 - 3.8 x 2.8) m2 x 2.6 m
say("GUITEST-OK")
