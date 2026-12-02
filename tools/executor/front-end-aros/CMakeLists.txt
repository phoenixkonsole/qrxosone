# QRX OS One 64: Intuition window on the public screen (QRXDesktop), cybergraphics for the pixels
if(CMAKE_SYSTEM_NAME STREQUAL "AROS")
    add_library(front-end-aros aros.h aros.cpp default_vdriver.h)
    target_link_libraries(front-end-aros syn68k romlib)
    target_include_directories(front-end-aros PUBLIC .)
endif()
