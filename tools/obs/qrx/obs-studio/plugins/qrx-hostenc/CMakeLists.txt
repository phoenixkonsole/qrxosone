cmake_minimum_required(VERSION 3.28...3.30)

# QRX OS One 64: H.264 encoded by the host (board service 16), AROS only
add_library(qrx-hostenc MODULE)
add_library(OBS::qrx-hostenc ALIAS qrx-hostenc)

target_sources(qrx-hostenc PRIVATE qrx-hostenc.c)
target_link_libraries(qrx-hostenc PRIVATE OBS::libobs)

set_target_properties_obs(qrx-hostenc PROPERTIES FOLDER plugins PREFIX "")
