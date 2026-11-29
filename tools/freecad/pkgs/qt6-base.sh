# Qt 6.8.3 for QRX OS One 64, static: Core, Gui, Widgets, OpenGL, OpenGLWidgets, Network, Xml,
# Concurrent, PrintSupport, with our platform plugin "aros" (qrx/qpa-aros: Intuition windows,
# OpenGL on the GL door) and mkspec (qrx/qt-mkspec). Qt's own copies of harfbuzz, libpng, libjpeg,
# pcre2; FreeType and zlib from the staging root. The host tools come from host-qt6 (QT_HOST_PATH).
rm -rf "$S/src/plugins/platforms/aros"; cp -r "$FC_TOOLS/qrx/qpa-aros" "$S/src/plugins/platforms/aros"
cp -r "$FC_TOOLS/qrx/qt-mkspec/aros-clang" "$S/mkspecs/"
cmake_build -DQT_HOST_PATH="$FC_HOST/qt6" -DQT_QMAKE_TARGET_MKSPEC=aros-clang -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_C_FLAGS_RELEASE=-DNDEBUG -DCMAKE_CXX_FLAGS_RELEASE=-DNDEBUG -DBUILD_SHARED_LIBS=OFF \
  -DQT_BUILD_EXAMPLES=OFF -DQT_BUILD_TESTS=OFF -DQT_BUILD_BENCHMARKS=OFF -DQT_BUILD_TOOLS_WHEN_CROSSCOMPILING=OFF \
  -DQT_QPA_DEFAULT_PLATFORM=aros -DQT_QPA_PLATFORMS=aros -DFEATURE_opengl=ON -DINPUT_opengl=desktop \
  -DOPENGL_INCLUDE_DIR="$FC_STAGE/include" -DOPENGL_opengl_LIBRARY="$FC_STAGE/lib/libGL.a" \
  -DOPENGL_gl_LIBRARY="$FC_STAGE/lib/libGL.a" -DOpenGL_GL_PREFERENCE=LEGACY \
  -DQRX_QGL_INCLUDE="$FC_STAGE/include" -DQRX_QGL_LIBRARY="$FC_STAGE/lib/libGL.a" \
  -DFEATURE_xcb=OFF -DFEATURE_xlib=OFF -DFEATURE_wayland=OFF -DFEATURE_dbus=OFF -DFEATURE_glib=OFF -DFEATURE_icu=OFF \
  -DFEATURE_egl=OFF -DFEATURE_eglfs=OFF -DFEATURE_linuxfb=OFF -DFEATURE_vnc=OFF -DFEATURE_vulkan=OFF \
  -DFEATURE_evdev=OFF -DFEATURE_libinput=OFF -DFEATURE_tslib=OFF -DFEATURE_mtdev=OFF -DFEATURE_libudev=OFF \
  -DFEATURE_openssl=OFF -DFEATURE_sql=OFF -DFEATURE_cups=OFF -DFEATURE_fontconfig=OFF -DFEATURE_freetype=ON \
  -DFEATURE_system_freetype=ON -DFEATURE_harfbuzz=ON -DFEATURE_system_harfbuzz=OFF -DFEATURE_system_png=OFF \
  -DFEATURE_system_jpeg=OFF -DFEATURE_system_pcre2=OFF -DFEATURE_system_zlib=ON -DFEATURE_zstd=OFF \
  -DFEATURE_brotli=OFF -DFEATURE_gssapi=OFF -DFEATURE_libproxy=OFF -DFEATURE_process=OFF -DFEATURE_library=OFF \
  -DFEATURE_sharedmemory=OFF -DFEATURE_systemsemaphore=OFF -DFEATURE_inotify=OFF -DFEATURE_poll_ppoll=OFF \
  -DFEATURE_poll_pollts=OFF -DFEATURE_forkfd_pidfd=OFF -DFEATURE_stack_protector=OFF -DFEATURE_reduce_relocations=OFF \
  -DFEATURE_printsupport=ON -DFEATURE_concurrent=ON -DFEATURE_network=ON -DFEATURE_xml=ON -DFEATURE_testlib=ON \
  -DFEATURE_sessionmanager=OFF -DFEATURE_accessibility=ON -DFEATURE_networkinterface=OFF -DFEATURE_dnslookup=OFF \
  -DFreetype_ROOT="$FC_STAGE" -DZLIB_ROOT="$FC_STAGE"
