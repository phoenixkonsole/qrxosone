# SIMDe 0.8.2: header-only. libobs uses it for its SSE intrinsics; on m68k64 these are plain C loops
# that clang vectorises where it can.
mkdir -p "$OBS_STAGE/include"; rm -rf "$OBS_STAGE/include/simde"
cp -r "$S/simde" "$OBS_STAGE/include/simde"
