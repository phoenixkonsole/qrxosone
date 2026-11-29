# wxWidgets 3.3 with its Qt toolkit (wxQt) on PawCAD's Qt 6.8.3 and its AROS platform plugin: every
# wxWidgets window is a Qt widget, Qt paints it into an Intuition window, wxGLCanvas is a
# QOpenGLWidget on the board's GL door. Static. The image formats from the staging root (libpng,
# libjpeg-turbo, zlib, expat); wxWebView without a backend (wxQt has none: wxWebView::New() returns
# nothing, PrusaSlicer then says so), no media, sound, secret store or GStreamer. NanoSVG is the
# staging root's (with Debian's nsvgRasterizeXY), not wxWidgets' own copy: PrusaSlicer has the same
# library compiled in (SL1_SVG.cpp), and two copies collide in a static link.
cmake_build -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_FLAGS_RELEASE=-DNDEBUG -DCMAKE_CXX_FLAGS_RELEASE=-DNDEBUG \
  -DQT_HOST_PATH="$FC_HOST/qt6" -DQt6_DIR="$PS_STAGE/lib/cmake/Qt6" -DCMAKE_PREFIX_PATH="$PS_STAGE" \
  -DwxBUILD_TOOLKIT=qt -DwxBUILD_SHARED=OFF -DwxBUILD_MONOLITHIC=OFF -DwxBUILD_SAMPLES=OFF -DwxBUILD_TESTS=OFF \
  -DwxBUILD_DEMOS=OFF -DwxBUILD_BENCHMARKS=OFF -DwxBUILD_INSTALL=ON -DwxBUILD_PRECOMP=OFF -DwxBUILD_STRIPPED_RELEASE=OFF \
  -DwxUSE_OPENGL=ON -DwxUSE_GLCANVAS_EGL=OFF -DwxUSE_WEBVIEW=ON -DwxUSE_WEBVIEW_CHROMIUM=OFF -DwxUSE_MEDIACTRL=OFF -DwxUSE_SOUND=OFF \
  -DwxUSE_LIBSDL=OFF -DwxUSE_SECRETSTORE=OFF -DwxUSE_LIBMSPACK=OFF -DwxUSE_LIBNOTIFY=OFF -DwxUSE_LIBGNOMEVFS=OFF \
  -DwxUSE_LIBLZMA=OFF -DwxUSE_LIBTIFF=OFF -DwxUSE_LIBWEBP=OFF -DwxUSE_NANOSVG=sys -DwxUSE_STC=OFF \
  -DNanoSVG_DIR="$PS_STAGE/lib/cmake/NanoSVG" \
  -DwxUSE_LIBPNG=sys -DwxUSE_LIBJPEG=sys -DwxUSE_ZLIB=sys -DwxUSE_EXPAT=sys -DwxUSE_REGEX=builtin \
  -DwxUSE_SOCKETS=OFF -DwxUSE_IPC=OFF -DwxUSE_PROTOCOL=OFF -DwxUSE_URL=OFF -DwxUSE_FS_INET=OFF -DwxUSE_WEBREQUEST=OFF \
  -DwxUSE_UIACTIONSIMULATOR=OFF -DwxUSE_DETECT_SM=OFF -DwxUSE_JOYSTICK=OFF -DwxUSE_FSWATCHER=OFF \
  -DwxUSE_PRIVATE_FONTS=OFF -DwxUSE_ARMHF=OFF -DwxUSE_SPELLCHECK=OFF \
  -DPNG_PNG_INCLUDE_DIR="$PS_STAGE/include" -DPNG_LIBRARY="$PS_STAGE/lib/libpng16.a" \
  -DJPEG_INCLUDE_DIR="$PS_STAGE/include" -DJPEG_LIBRARY="$PS_STAGE/lib/libjpeg.a" -DZLIB_ROOT="$PS_STAGE" \
  -DEXPAT_INCLUDE_DIR="$PS_STAGE/include" -DEXPAT_LIBRARY="$PS_STAGE/lib/libexpat.a" \
  -DOPENGL_INCLUDE_DIR="$PS_STAGE/include" -DOPENGL_gl_LIBRARY="$PS_STAGE/lib/libGL.a" \
  -DOPENGL_glu_LIBRARY="$PS_STAGE/lib/libGLU.a" -DOpenGL_GL_PREFERENCE=LEGACY
# headers the installation leaves out but PrusaSlicer includes on toolkits with the generic
# wxDataViewCtrl (wx/generic/private/markuptext.h), and our wxWebView history item for wxQt
I="$PS_STAGE/include/wx-3.3/wx"
mkdir -p "$I/generic/private" "$I/qt"
cp "$S"/include/wx/generic/private/*.h "$I/generic/private/"
cp "$S/include/wx/qt/webviewhistoryitem.h" "$I/qt/"
# wx-config names the system NanoSVG by its CMake targets (-lNanoSVG::nanosvg); the libraries are
# libnanosvg.a and libnanosvgrast.a
sed -i 's/-lNanoSVG::nanosvgrast/-lnanosvgrast/g; s/-lNanoSVG::nanosvg/-lnanosvg/g' "$PS_STAGE"/lib/wx/config/*
