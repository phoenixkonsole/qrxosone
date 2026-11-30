# Python for meson's cross builds of extension modules (pkgs/numpy.sh): the build machine's
# interpreter answers sysconfig questions with the target's values (QRX OS One 64's Python 3.13 in
# the staging root), so meson compiles against the target's pyconfig.h. Used through
# qrx/crosspython/python3, never for running build scripts that import the target's modules.
import os, sys, sysconfig
stage = os.environ.get("QRX_CROSS_PYTHON_STAGE")
if stage:
    inc = os.path.join(stage, "include", "python3.13")
    _get_paths = sysconfig.get_paths
    def get_paths(scheme=None, vars=None, expand=True):
        p = dict(_get_paths(scheme, vars, expand) if scheme else _get_paths(vars=vars, expand=expand))
        p["include"] = p["platinclude"] = inc
        return p
    sysconfig.get_paths = get_paths
