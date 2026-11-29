# nlohmann/json 3.11.3 from the PawCAD archive: headers with the CMake package files PrusaSlicer
# looks for (find_package(nlohmann_json)); PawCAD's own step installs the headers only
cmake_build -DJSON_BuildTests=OFF -DJSON_Install=ON -DJSON_MultipleHeaders=ON
