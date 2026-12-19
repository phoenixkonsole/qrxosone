# PawCAD's Assembly workbench in QRX OS One 64 (FreeCAD -c): FreeCAD's own core tests of the
# workbench, then a fixed joint solved by OndselSolver, checked against the expected placement
import sys, time, unittest
import FreeCAD as App, Part

def say(text):
    print(text)
    if sys.__stdout__:
        sys.__stdout__.write(text + "\n"); sys.__stdout__.flush()

t0 = time.time()
say("ASMTEST: start")
import UtilsAssembly, JointObject
from AssemblyTests.TestCore import TestCore
res = unittest.TextTestRunner(stream=sys.__stdout__ or sys.stdout, verbosity=1).run(
    unittest.defaultTestLoader.loadTestsFromTestCase(TestCore))
say("ASMTEST: core tests %d run, %d failures, %d errors" % (res.testsRun, len(res.failures), len(res.errors)))

# a fixed joint: the free box's top face corner is put onto the grounded box's top face corner
doc = App.newDocument("Baugruppe")
asm = doc.addObject("Assembly::AssemblyObject", "Assembly")
joints = asm.newObject("Assembly::JointGroup", "Joints")
free = asm.newObject("Part::Box", "Frei")
free.Placement = App.Placement(App.Vector(10, 20, 30), App.Rotation(15, 25, 35))
fixed = asm.newObject("Part::Box", "Fest")
fixed.Length = 20
fixed.Placement = App.Placement(App.Vector(40, 50, 60), App.Rotation(45, 55, 65))
doc.recompute()   # the boxes need their shapes before a joint can refer to their faces
ground = joints.newObject("App::FeaturePython", "Grounded")
JointObject.GroundedJoint(ground, fixed)
joint = joints.newObject("App::FeaturePython", "Fixed")
JointObject.Joint(joint, 0)
t1 = time.time()
joint.Proxy.setJointConnectors(joint, [[fixed, ["Face6", "Vertex7"]], [free, ["Face6", "Vertex7"]]])
doc.recompute()
dt = time.time() - t1
# Face6/Vertex7 is the corner (L, W, H) of each box: the free box's corner lands on the fixed one's
want = fixed.Placement.multVec(App.Vector(20, 10, 10))
got = free.Placement.multVec(App.Vector(10, 10, 10))
dist = (want - got).Length
say("ASMTEST: solved in %.1f s, corner distance %.6f mm, rotations equal %s"
    % (dt, dist, free.Placement.Rotation.isSame(fixed.Placement.Rotation, 1e-6)))
say("ASMTEST: time %.1f s" % (time.time() - t0))
ok = res.wasSuccessful() and dist < 1e-6 and free.Placement.Rotation.isSame(fixed.Placement.Rotation, 1e-6)
say("ASMTEST-OK" if ok else "ASMTEST-FAILED")
