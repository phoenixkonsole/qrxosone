#!/usr/bin/env python3
"""Generates the PowerPC bridge from classic Mac programs to Quesa (QuickDraw 3D) for Executor 2000.

    gen_bridge.py QUESA_INCLUDE_DIR NAMES_FILE OUT.cpp

NAMES_FILE lists the QD3D functions programs import (one per line, e.g. from qrx-mactriage --imports).
Each becomes a bridge function (rt::Call: the arguments as the PowerPC calling conventions place them in r3.. / f1..), converts them (qrx_qd3d_rt.h:
object handles, structs in guest memory) and calls Quesa.  Functions whose types the generator does not
know are listed at the end of OUT.cpp and get no entry; they go into qrx_qd3d_manual.cpp by hand.
"""
import os, re, sys
sys.path.insert(0, __import__("os").path.dirname(__file__))
from q3protos import protos

# QD3D object references: opaque, become 32-bit handles for the guest
OBJ = re.compile(r'^TQ3(\w*Object|AttributeSet|GroupPosition|Object)$')
# scalars passed in a GPR
SCALAR = {"TQ3Uns32", "TQ3Int32", "TQ3Boolean", "TQ3Status", "TQ3ObjectType", "TQ3AttributeType",
          "TQ3BackfacingStyle", "TQ3FillStyle", "TQ3InterpolationStyle", "TQ3Error", "TQ3ViewStatus",
          "TQ3TextureFilter", "TQ3ComputeBounds", "TQ3PickDetail", "TQ3RaveEngineID", "TQ3RaveVendorID",
          "TQ3FileMode", "TQ3Uns16", "TQ3Int16", "TQ3Uns8", "TQ3Int8", "TQ3Switching", "TQ3ElementType", "TQ3XAttributeMask"}
# structs made only of 32-bit floats/ints (no pointers, no objects): pointed at directly on a
# big-endian guest, copied with a byte swap per word on a little-endian host
PURE = {"TQ3Point2D", "TQ3Point3D", "TQ3Vector2D", "TQ3Vector3D", "TQ3Matrix3x3", "TQ3Matrix4x4",
        "TQ3Area", "TQ3BoundingBox", "TQ3BoundingSphere", "TQ3CameraPlacement", "TQ3RationalPoint4D",
        "TQ3ViewAngleAspectCameraData", "TQ3DirectionalLightData", "TQ3LightData", "TQ3FogStyleData",
        "TQ3ColorRGB", "TQ3ColorARGB", "TQ3Param2D", "TQ3Tangent2D", "TQ3Quaternion", "TQ3Ray3D",
        "TQ3PointLightData", "TQ3SpotLightData", "TQ3CameraRange", "TQ3CameraViewPort", "TQ3CameraData",
        "TQ3RationalPoint3D", "TQ3Matrix3x3", "TQ3PlaneEquation", "TQ3WindowPointPickData"}
# structs that contain objects or pointers: converters in qrx_qd3d_rt.h (In<...>/Out<...>)
DEEP = {"TQ3TriMeshData", "TQ3PolygonData", "TQ3PolyLineData", "TQ3LineData", "TQ3Mipmap",
        "TQ3PixmapDrawContextData", "TQ3TriangleData", "TQ3PointData", "TQ3MeshData"}


def clean(t):
    t = re.sub(r'\b_N(ullable|onnull)\b', '', t)
    return re.sub(r'\s+', ' ', t).replace(" *", "*").strip()


def classify(t):
    t = clean(t)
    const = t.startswith("const ")
    base = t[6:] if const else t
    if base == "float":
        return ("float", base)
    if base in SCALAR or base.startswith("TQ3Rave") and not base.endswith("*"):
        return ("scalar", base)
    if OBJ.match(base):
        return ("obj", base)
    if base.endswith("**"):
        return (None, base)
    if base.endswith("*"):
        inner = base[:-1]
        if OBJ.match(inner):
            return ("objout", inner)
        if inner in SCALAR:
            return ("scalarptr", inner)
        if inner in PURE:
            return ("pure_in" if const else "pure_io", inner)
        if inner in DEEP:
            return ("deep_in" if const else "deep_io", inner)
        if inner in ("void", "unsigned char", "char", "TQ3Uns8"):
            return ("raw", base)
    return (None, base)


def gen(protos, names):
    out, unknown = [], []
    for n in names:
        if n not in protos:
            continue
        ret, args = protos[n]
        rk = classify(ret) if clean(ret) != "void" else ("void", "void")
        kinds = [classify(a) for a in args]
        retarg = None
        if rk[0] in ("pure_in", "pure_io"):
            # Q3Matrix4x4_Multiply and friends return their result argument: give the guest its address
            cands = [i for i, k in enumerate(kinds) if k == ("pure_io", rk[1])]
            if cands:
                retarg = cands[-1]
        if (rk[0] in (None, "raw", "pure_in", "pure_io", "deep_in", "deep_io", "objout", "scalarptr")
                and retarg is None) or any(k[0] is None for k in kinds):
            unknown.append(f"{n}: {ret} ({', '.join(args)})")
            continue
        gpr, fpr, pre, post, call = 3, 1, [], [], []
        for i, (k, t) in enumerate(kinds):
            v = f"a{i}"
            if k == "float":
                pre.append(f"float {v} = (float)c.f[{fpr}];")
                fpr += 1
                gpr += 1                      # a double word in the parameter area: one GPR slot here (float is promoted to the FPR, its 4-byte slot)
            else:
                src = f"rt::arg(c, {gpr})"
                gpr += 1
                if k == "scalar":
                    pre.append(f"{t} {v} = ({t}){src};")
                elif k == "obj":
                    pre.append(f"{t} {v} = rt::obj<{t}>({src});")
                elif k == "objout":
                    pre.append(f"rt::ObjOut<{t}> {v}({src});")
                    call.append(f"{v}.ptr()")
                    continue
                elif k == "scalarptr":
                    pre.append(f"rt::Words<{t}> {v}({src}, true);")
                    call.append(f"{v}.ptr()")
                    continue
                elif k in ("pure_in", "pure_io"):
                    pre.append(f"rt::Words<{t}> {v}({src}, {'false' if k == 'pure_in' else 'true'});")
                    call.append(f"{v}.ptr()")
                    continue
                elif k in ("deep_in", "deep_io"):
                    pre.append(f"rt::Deep<{t}> {v}({src}, {'false' if k == 'deep_in' else 'true'});")
                    call.append(f"{v}.ptr()")
                    continue
                elif k == "raw":
                    pre.append(f"{t} {v} = ({t})rt::host({src});")
            call.append(v)
        body = "\n        ".join(pre)
        cc = f"::{n}({', '.join(call)})"
        if rk[0] == "void":
            res = f"{cc};"
        elif rk[0] == "float":
            res = f"c.f1 = {cc};"
        elif retarg is not None:
            res = f"{cc};\n        c.r3 = a{retarg}.guest();"
        elif rk[0] == "obj":
            res = f"c.r3 = rt::handle({cc});"
        else:
            res = f"c.r3 = (uint32_t){cc};"
        out.append(f"    rt::entry(\"{n}\", [](rt::Call &c) {{\n        {body}\n        {res}\n    }});")
    return out, unknown


def main():
    inc, names_file, dst = sys.argv[1:4]
    p = protos(inc)
    names = [l.strip() for l in open(names_file) if l.strip()]
    entries, unknown = gen(p, names)
    with open(dst, "w") as f:
        f.write("/* Generated by tools/executor/qd3d/gen_bridge.py: do not edit.\n"
                " * PowerPC entries of QuickDraw 3D on Quesa for Executor 2000 (see qrx_qd3d_rt.h). */\n")
        f.write("#include \"qrx_qd3d_rt.h\"\n\nnamespace qrx_qd3d\n{\nvoid registerGenerated()\n{\n")
        f.write("\n".join(entries))
        f.write("\n}\n}\n\n/* by hand (qrx_qd3d_quesa.cpp, qrx_qd3d_executor.cpp):\n")
        for u in unknown:
            f.write(f" *   {u}\n")
        f.write(" */\n")
    # the names alone, for the Mac side of the door (it has no Quesa): qrx_qd3d_names.inc
    with open(os.path.join(os.path.dirname(dst) or ".", "qrx_qd3d_names.inc"), "w") as f:
        f.write("/* Generated by tools/executor/qd3d/gen_bridge.py: the QuickDraw 3D functions of the bridge. */\n")
        for n in names:
            f.write(f"\"{n}\",\n")
    print(f"{len(entries)} generated, {len(unknown)} by hand -> {dst}")


if __name__ == "__main__":
    main()
