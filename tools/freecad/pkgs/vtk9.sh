# VTK 9.6.2, only what SMESH and FEM's post-processing use (data model, filters, the XML and legacy
# readers and writers); no rendering (FreeCAD shows results with Coin), no Python wrapping.
# Threads through std::thread (VTK's SMP), static like everything here.
MODS=(CommonCore CommonDataModel CommonExecutionModel CommonTransforms CommonMisc CommonSystem
      FiltersCore FiltersGeneral FiltersExtraction FiltersSources FiltersGeometry FiltersVerdict
      FiltersModeling IOXML IOLegacy IOParallelXML)
EN=(); for m in "${MODS[@]}"; do EN+=("-DVTK_MODULE_ENABLE_VTK_$m=YES"); done
cmake_build -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_FLAGS_RELEASE=-DNDEBUG -DCMAKE_C_FLAGS_RELEASE=-DNDEBUG \
  -DBUILD_SHARED_LIBS=OFF -DVTK_BUILD_ALL_MODULES=OFF -DVTK_BUILD_TESTING=OFF -DVTK_BUILD_EXAMPLES=OFF \
  -DVTK_BUILD_DOCUMENTATION=OFF -DVTK_WRAP_PYTHON=OFF -DVTK_WRAP_JAVA=OFF -DVTK_ENABLE_WRAPPING=OFF \
  -DVTK_GROUP_ENABLE_Rendering=NO -DVTK_GROUP_ENABLE_StandAlone=DONT_WANT -DVTK_GROUP_ENABLE_Imaging=DONT_WANT \
  -DVTK_GROUP_ENABLE_Views=NO -DVTK_GROUP_ENABLE_Web=NO -DVTK_GROUP_ENABLE_Qt=NO -DVTK_GROUP_ENABLE_MPI=NO \
  -DVTK_USE_MPI=OFF -DVTK_USE_CUDA=OFF -DVTK_ENABLE_VISKORES_OVERRIDES=OFF -DVTK_ENABLE_LOGGING=OFF \
  -DVTK_SMP_IMPLEMENTATION_TYPE=STDThread -DVTK_ENABLE_REMOTE_MODULES=OFF -DVTK_INSTALL_SDK=ON \
  -DVTK_USE_EXTERNAL=OFF "${EN[@]}" \
  `# what Debian's archive leaves out: from the staging root` \
  -DVTK_MODULE_USE_EXTERNAL_VTK_zlib=ON -DVTK_MODULE_USE_EXTERNAL_VTK_expat=ON -DVTK_MODULE_USE_EXTERNAL_VTK_lzma=ON \
  -DVTK_MODULE_USE_EXTERNAL_VTK_lz4=ON -DVTK_MODULE_USE_EXTERNAL_VTK_utf8=ON -DVTK_MODULE_USE_EXTERNAL_VTK_eigen=ON \
  -DVTK_MODULE_USE_EXTERNAL_VTK_nlohmannjson=ON -DVTK_MODULE_USE_EXTERNAL_VTK_jsoncpp=ON
