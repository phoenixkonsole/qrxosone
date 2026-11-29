# OBS Studio 32.2.2 with its Qt GUI for QRX OS One 64 (PawCast): patches/obs-studio/qrx-aros.patch on
# the unchanged archive, our own files from qrx/obs-studio copied in (the AROS platform of libobs,
# libobs-opengl on the GL 3.3 door, audio monitoring on the board, qrx-capture, the frontend's
# platform files). On the AROS CMake platform libobs, libobs-opengl and the plugins are static archives;
# link-program.sh links them into one program, each module with its own symbol prefix.
cp -r "$OBS_TOOLS/qrx/obs-studio/." "$S/"
# PawCast's icon instead of OBS's (window, About, tray)
python3 -I "$OBS_TOOLS/branding/make-branding.py" "$OBS_WORK/branding" >/dev/null
cp "$OBS_WORK/branding/obs.png" "$S/frontend/forms/images/obs.png"
# CMAKE_SYSTEM_NAME on the command line: OBS decides its platform (cmake/common/osconfig.cmake)
# before project() reads the toolchain file
cmake_build -DCMAKE_SYSTEM_NAME=AROS -DOBS_VERSION_OVERRIDE="$OBS_VERSION" -DOBS_COMPILE_DEPRECATION_AS_WARNING=ON \
  -DCMAKE_COMPILE_WARNING_AS_ERROR=OFF -DENABLE_CCACHE=OFF \
  -DENABLE_SCRIPTING=OFF -DENABLE_BROWSER=OFF -DENABLE_WEBSOCKET=OFF -DENABLE_VLC=OFF -DENABLE_WEBRTC=OFF \
  -DENABLE_NEW_MPEGTS_OUTPUT=OFF -DENABLE_AJA=OFF -DENABLE_DECKLINK=OFF -DENABLE_WHATSNEW=OFF \
  -DENABLE_SERVICE_UPDATES=OFF -DENABLE_RNNOISE=ON -DENABLE_SPEEXDSP=ON -DENABLE_HEVC=ON -DENABLE_FREETYPE=ON \
  -DENABLE_PULSEAUDIO=OFF -DENABLE_WAYLAND=OFF -DENABLE_PLUGINS=ON -DENABLE_FRONTEND=ON \
  -DQT_HOST_PATH="$OBS_HOST/qt6" -DQt6_DIR="$OBS_STAGE/lib/cmake/Qt6" \
  -DUthash_INCLUDE_DIR="$OBS_STAGE/include" -DSIMDe_INCLUDE_DIR="$OBS_STAGE/include" \
  -DFreetype_ROOT="$OBS_STAGE" -DZLIB_ROOT="$OBS_STAGE" -DMbedTLS_ROOT="$OBS_STAGE" \
  -DMBEDTLS_INCLUDE_DIR="$OBS_STAGE/include" -DMBEDTLS_LIBRARY="$OBS_STAGE/lib/libmbedtls.a" \
  -DMBEDX509_LIBRARY="$OBS_STAGE/lib/libmbedx509.a" -DMBEDCRYPTO_LIBRARY="$OBS_STAGE/lib/libmbedcrypto.a" \
  -DLibx264_ROOT="$OBS_STAGE" -DCURL_ROOT="$OBS_STAGE" -DCMAKE_PREFIX_PATH="$OBS_STAGE" \
  -Dnlohmann_json_DIR="$OBS_TOOLS/qrx/cmake-shims/nlohmann_json" \
  -DQRX_APP_NAME="$OBS_APP_NAME" -DQRX_APP_VERSION="$OBS_APP_VERSION"
"$OBS_TOOLS/link-program.sh"
