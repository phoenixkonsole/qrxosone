# OndselSolver, the solver of the Assembly workbench (FreeCAD builds it as a git submodule; Debian's
# FreeCAD source has it as its own package): a static library, no executable, no tests
cmake_build -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_FLAGS_RELEASE=-DNDEBUG \
  -DONDSELSOLVER_BUILD_SHARED=OFF -DONDSELSOLVER_BUILD_EXE=OFF -DONDSELSOLVER_BUILD_TESTS=OFF
