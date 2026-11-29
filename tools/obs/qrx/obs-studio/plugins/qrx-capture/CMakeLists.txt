cmake_minimum_required(VERSION 3.28...3.30)

# QRX OS One 64: capture of the Workbench screen (or any public screen), AROS only
add_library(qrx-capture MODULE)
add_library(OBS::qrx-capture ALIAS qrx-capture)

target_sources(qrx-capture PRIVATE qrx-capture.c qrx-screen-source.c)
target_link_libraries(qrx-capture PRIVATE OBS::libobs)

set_target_properties_obs(qrx-capture PROPERTIES FOLDER plugins PREFIX "")
