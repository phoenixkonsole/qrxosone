# the archive leaves out the Khronos OpenCL headers (gegl/opencl/CL); take the host's (opencl-c-headers).
# OpenCL is not used on AROS, GEGL only needs the declarations to build.
mkdir -p "$S/gegl/opencl/CL"
for f in $(sed -n "s|^ *'CL/\([^']*\)',\?$|\1|p" "$S/gegl/opencl/meson.build"); do
  [ -f "$S/gegl/opencl/CL/$f" ] || cp "/usr/include/CL/$f" "$S/gegl/opencl/CL/$f" 2>/dev/null || : > "$S/gegl/opencl/CL/$f"
done
# GEGL with the libraries GIMP uses; operations are modules (ld -r objects, linked into GIMP)
meson_build -Ddocs=false -Dgtk-doc=false -Dgi-docgen=disabled -Dworkshop=false -Dintrospection=false -Dvapigen=disabled \
  -Drelocatable-bundle=no -Dgdk-pixbuf=enabled -Dgexiv2=disabled -Dgraphviz=disabled -Djasper=disabled -Dlcms=enabled \
  -Dlensfun=disabled -Dlibav=disabled -Dlibraw=disabled -Dlibrsvg=enabled -Dlibspiro=disabled -Dlibtiff=enabled \
  -Dlibv4l=disabled -Dlibv4l2=disabled -Dlua=disabled -Dmrg=disabled -Dmaxflow=disabled -Dopenexr=disabled \
  -Dopenmp=disabled -Dcairo=enabled -Dpango=enabled -Dpangocairo=enabled -Dpoppler=disabled -Dpygobject=disabled \
  -Dsdl1=disabled -Dsdl2=disabled -Dsdl3=disabled -Dumfpack=disabled -Dwebp=enabled
mkdir -p "$GIMP_STAGE/include/CL" && cp "$S"/gegl/opencl/CL/*.h "$GIMP_STAGE/include/CL/"   # GEGL's opencl.h includes <CL/cl.h>
