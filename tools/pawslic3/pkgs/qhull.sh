# Qhull 2020.2: convex hulls (object footprints, arrange, SLA pad); the static libraries only
cmake_build -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=OFF -DBUILD_STATIC_LIBS=ON -DQHULL_ENABLE_TESTING=OFF \
  -DBUILD_APPLICATIONS=OFF -DLINK_APPS_SHARED=OFF
