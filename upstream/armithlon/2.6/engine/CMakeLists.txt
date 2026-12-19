cmake_minimum_required(VERSION 3.16)
project(qrx68100_foundation C)
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
add_library(qrx68100_core STATIC src/interpreter.c src/jit_a64.c src/virt.c src/media.c src/gpu2d.c src/glide3d.c src/accel.c src/gl_compat.c src/bench_scene.c src/x11_bridge.c src/qrx86_gpu.c src/qrx86_ipc.c src/qrx86_input.c src/media_demo.c src/cpu_vm.c src/boot_monitor.c src/qrx_block.c src/qrx_hostfs.c src/qrx_memory.c src/qrx_hunk.c full68k/qrx_hostnet.c full68k/qrx_netpolicy.c full68k/qrx_vault.c full68k/qrx_hostctl.c bootshell/qrx_bootshell.c)
target_include_directories(qrx68100_core PUBLIC include)
find_package(Threads REQUIRED)
target_link_libraries(qrx68100_core PUBLIC Threads::Threads)
# The users' encrypted homes (qrx_vault.c) need OpenSSL 3.5 or later: ML-KEM and Argon2id. Linked
# statically, so the bundle needs no OpenSSL of its own. Without it the system has no users.
set(QRX_OPENSSL_ROOT "/opt/homebrew/opt/openssl@3.6" CACHE PATH "OpenSSL 3.5+ with a static libcrypto")
if(NOT APPLE)
  # Linux (Raspberry Pi OS 13 "Trixie" ships OpenSSL 3.5): the system's libcrypto
  find_package(OpenSSL 3.5 QUIET COMPONENTS Crypto)
endif()
if(EXISTS "${QRX_OPENSSL_ROOT}/lib/libcrypto.a")
  set(QRX_VAULT_CRYPTO "${QRX_OPENSSL_ROOT}/lib/libcrypto.a")
  set_source_files_properties(full68k/qrx_vault.c PROPERTIES
    COMPILE_DEFINITIONS QRX_HAVE_OPENSSL INCLUDE_DIRECTORIES "${QRX_OPENSSL_ROOT}/include")
elseif(OPENSSL_FOUND)
  set(QRX_VAULT_CRYPTO OpenSSL::Crypto)
  set_source_files_properties(full68k/qrx_vault.c PROPERTIES COMPILE_DEFINITIONS QRX_HAVE_OPENSSL)
else()
  message(WARNING "no OpenSSL 3.5+ at ${QRX_OPENSSL_ROOT}: QRX OS One will have no user accounts")
  set(QRX_VAULT_CRYPTO "")
endif()
target_link_libraries(qrx68100_core PUBLIC ${QRX_VAULT_CRYPTO})
target_compile_options(qrx68100_core PRIVATE -Wall -Wextra -Wpedantic)
if(NOT APPLE)
  target_link_libraries(qrx68100_core PUBLIC m)
endif()
add_executable(qrx68100_smoke src/main.c)
target_link_libraries(qrx68100_smoke PRIVATE qrx68100_core)
add_executable(qrx68100_vm src/virt_main.c)
target_link_libraries(qrx68100_vm PRIVATE qrx68100_core)
add_executable(qrx68100_tests tests/vm_tests.c)
target_link_libraries(qrx68100_tests PRIVATE qrx68100_core)
target_compile_options(qrx68100_tests PRIVATE -Wall -Wextra -Wpedantic)
enable_testing()
add_test(NAME foundation_smoke COMMAND qrx68100_smoke)
add_test(NAME vm_unit_tests COMMAND qrx68100_tests)
add_test(NAME virtual_boot_monitor COMMAND qrx68100_vm)

add_executable(qrx_gpu_bridge_tests tests/gpu_bridge_tests.c)
target_link_libraries(qrx_gpu_bridge_tests PRIVATE qrx68100_core)
add_test(NAME guest_gpu_bridge_and_pcm_dma COMMAND qrx_gpu_bridge_tests)
add_executable(qrx_glide3d_tests tests/glide3d_tests.c)
target_link_libraries(qrx_glide3d_tests PRIVATE qrx68100_core)
add_test(NAME guest_glide3d_triangle_texture COMMAND qrx_glide3d_tests)
add_executable(qrx_media_tests tests/media_tests.c)
target_link_libraries(qrx_media_tests PRIVATE qrx68100_core)
add_test(NAME mmio_media_devices COMMAND qrx_media_tests)

if(APPLE)
  enable_language(OBJC)
  find_library(COCOA_FRAMEWORK Cocoa REQUIRED)
  find_library(METAL_FRAMEWORK Metal REQUIRED)
  find_library(METALKIT_FRAMEWORK MetalKit REQUIRED)
  find_library(AUDIO_FRAMEWORK AudioToolbox REQUIRED)
  add_executable(armithlon_native macos/armithlon_mac.m macos/qrx_metal_renderer.m)
  target_include_directories(armithlon_native PRIVATE include)
  target_link_libraries(armithlon_native PRIVATE qrx68100_core
    ${COCOA_FRAMEWORK} ${METAL_FRAMEWORK} ${METALKIT_FRAMEWORK} ${AUDIO_FRAMEWORK})
  target_compile_options(armithlon_native PRIVATE -Wall -Wextra -fobjc-arc)
  add_executable(qrx_bench_metal macos/bench_metal.m)
  target_link_libraries(qrx_bench_metal PRIVATE qrx68100_core ${METAL_FRAMEWORK} ${COCOA_FRAMEWORK})
  target_compile_options(qrx_bench_metal PRIVATE -Wall -Wextra -fobjc-arc)
  # Native Cocoa frontend boots the same real 68k guest firmware as the CLI;
  # NOT an AROS Workbench or a full Amiga chipset emulator.
  add_executable(qrx68100_desktop_qrx macos/qrx_boot_desktop.m)
  target_include_directories(qrx68100_desktop_qrx PRIVATE include)
  target_link_libraries(qrx68100_desktop_qrx PRIVATE qrx68100_core ${COCOA_FRAMEWORK})
  target_compile_options(qrx68100_desktop_qrx PRIVATE -Wall -Wextra -fobjc-arc)
endif()

add_executable(qrx68100_media_demo src/media_demo_main.c)
target_link_libraries(qrx68100_media_demo PRIVATE qrx68100_core)
if(NOT APPLE)
  target_link_libraries(qrx68100_media_demo PRIVATE m)
endif()
add_test(NAME native_media_68k_demo COMMAND qrx68100_media_demo)

# Regression tests use assert() for actual checks. Do not let Release/RelWithDebInfo
# silently disable those checks via -DNDEBUG.
foreach(test_target qrx68100_tests qrx_media_tests qrx_gpu_bridge_tests qrx_glide3d_tests)
  if(MSVC)
    target_compile_options(${test_target} PRIVATE /UNDEBUG)
  else()
    target_compile_options(${test_target} PRIVATE -UNDEBUG)
  endif()
endforeach()

# Vulkan loader probe: actual VkInstance/VkDevice creation, without requiring
# SDK headers at build time. NOT a Vulkan graphics backend yet.
add_executable(qrx_vulkan_probe src/vulkan_probe.c)
if(CMAKE_DL_LIBS)
  target_link_libraries(qrx_vulkan_probe PRIVATE ${CMAKE_DL_LIBS})
endif()

add_executable(qrx_accel_tests tests/accel_tests.c)
target_link_libraries(qrx_accel_tests PRIVATE qrx68100_core)
target_compile_options(qrx_accel_tests PRIVATE -Wall -Wextra -Wpedantic -UNDEBUG)
add_test(NAME native_metal_command_stream_and_qrx86_surface COMMAND qrx_accel_tests)
add_executable(qrx86_ipc_tests tests/qrx86_ipc_tests.c)
target_link_libraries(qrx86_ipc_tests PRIVATE qrx68100_core)
target_compile_options(qrx86_ipc_tests PRIVATE -Wall -Wextra -Wpedantic -UNDEBUG)
add_test(NAME qrx86_hle_guest_frame_host_ipc COMMAND qrx86_ipc_tests)
add_executable(qrx86_frame_demo src/qrx86_frame_demo.c)
target_link_libraries(qrx86_frame_demo PRIVATE qrx68100_core)

add_executable(qrx86_input_tests tests/qrx86_input_tests.c)
target_link_libraries(qrx86_input_tests PRIVATE qrx68100_core)
target_compile_options(qrx86_input_tests PRIVATE -UNDEBUG -Wall -Wextra -Wpedantic)
add_test(NAME qrx86_host_interactive_input_protocol COMMAND qrx86_input_tests)

# Optional actual Vulkan GPU transfer renderer: 2D offscreen clear/copy/image
# with GPU readback. Requires the official SDK and an installed Vulkan ICD.
# A device probe alone is NOT counted as accelerated rendering.
find_package(Vulkan QUIET)
if(Vulkan_FOUND)
  add_executable(qrx_vulkan_offscreen src/vulkan_offscreen.c)
  target_link_libraries(qrx_vulkan_offscreen PRIVATE qrx68100_core Vulkan::Vulkan)
  target_compile_options(qrx_vulkan_offscreen PRIVATE -Wall -Wextra -Wpedantic)
endif()

# ARMITHLON 0.9: guest OpenGL immediate-mode -> native GPU command stream.
add_executable(qrx_gl_compat_tests tests/gl_compat_tests.c)
target_link_libraries(qrx_gl_compat_tests PRIVATE qrx68100_core)
target_compile_options(qrx_gl_compat_tests PRIVATE -UNDEBUG -Wall -Wextra -Wpedantic)
add_test(NAME qrx86_opengl_subset_to_gpu_commands COMMAND qrx_gl_compat_tests)
add_executable(qrx86_command_ipc_tests tests/qrx86_command_ipc_tests.c)
target_link_libraries(qrx86_command_ipc_tests PRIVATE qrx68100_core)
target_compile_options(qrx86_command_ipc_tests PRIVATE -UNDEBUG -Wall -Wextra -Wpedantic)
add_test(NAME qrx86_opengl_command_ipc_to_metal_stream COMMAND qrx86_command_ipc_tests)
# Optional real Vulkan graphics pipeline. The offline developer kit includes GLSL;
# glslangValidator compiles immutable SPIR-V at build time, not guest shaders.
find_program(QRX_GLSLANG_VALIDATOR NAMES glslangValidator)
if(Vulkan_FOUND AND QRX_GLSLANG_VALIDATOR)
  set(QRX_VERT_SPV "${CMAKE_CURRENT_BINARY_DIR}/qrx3d.vert.spv")
  set(QRX_FRAG_SPV "${CMAKE_CURRENT_BINARY_DIR}/qrx3d.frag.spv")
  add_custom_command(OUTPUT "${QRX_VERT_SPV}"
     COMMAND "${QRX_GLSLANG_VALIDATOR}" -V -S vert -o "${QRX_VERT_SPV}" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/qrx3d.vert"
     DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/shaders/qrx3d.vert" VERBATIM)
  add_custom_command(OUTPUT "${QRX_FRAG_SPV}"
     COMMAND "${QRX_GLSLANG_VALIDATOR}" -V -S frag -o "${QRX_FRAG_SPV}" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/qrx3d.frag"
     DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/shaders/qrx3d.frag" VERBATIM)
  add_executable(qrx_vulkan_3d src/vulkan_3d.c "${QRX_VERT_SPV}" "${QRX_FRAG_SPV}")
  target_link_libraries(qrx_vulkan_3d PRIVATE qrx68100_core Vulkan::Vulkan)
  target_compile_definitions(qrx_vulkan_3d PRIVATE QRX_VK_VERT_SPV="${QRX_VERT_SPV}" QRX_VK_FRAG_SPV="${QRX_FRAG_SPV}")
  target_compile_options(qrx_vulkan_3d PRIVATE -Wall -Wextra -Wpedantic)
else()
  message(STATUS "ARMITHLON Vulkan3D: Vulkan SDK + glslangValidator required; no fake backend built")
endif()

# ARMITHLON 1.0 original MIT benchmark scene and API-specific encoder tests.
add_executable(qrx_bench_api benchmarks/bench_api.c)
target_link_libraries(qrx_bench_api PRIVATE qrx68100_core)
add_executable(qrx_bench_scene_tests tests/bench_scene_tests.c)
target_link_libraries(qrx_bench_scene_tests PRIVATE qrx68100_core)
target_compile_options(qrx_bench_scene_tests PRIVATE -UNDEBUG -Wall -Wextra -Wpedantic)
add_test(NAME qrx_bench_reference_scene COMMAND qrx_bench_scene_tests)
add_test(NAME qrx_bench_glide_mmio COMMAND qrx_bench_api glide-mmio --frames 2 --warmup 1)
add_test(NAME qrx_bench_opengl_hle COMMAND qrx_bench_api opengl-hle --frames 2 --warmup 1)
add_test(NAME qrx_bench_cpu_renderer COMMAND qrx_bench_api cpu --frames 2 --warmup 1)

# ARMITHLON 1.1 external benchmark adapters: hermetic tests, no GPU/SDK/network.
find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND)
  add_test(NAME external_benchmark_adapters
           COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/../tools/test-external-benchmarks.py")
endif()

# ARMITHLON 1.2: native Linux-i386 X11 framebuffer -> GPU IPC/Metal bridge.
add_executable(qrx_x11_bridge_tests tests/x11_bridge_tests.c)
target_link_libraries(qrx_x11_bridge_tests PRIVATE qrx68100_core)
target_compile_options(qrx_x11_bridge_tests PRIVATE -UNDEBUG -Wall -Wextra -Wpedantic)
add_test(NAME linux_i386_x11_to_metal_ipc COMMAND qrx_x11_bridge_tests)

# ARMITHLON 1.3: reproducible benchmark & QRX X11 patch tests.
if(Python3_Interpreter_FOUND)
  add_test(NAME qrx_x11_input_patch_contract
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/../tools/test-patch-qrx86-x11-input.py")
  add_test(NAME qrx86_crossos_benchmark_classification
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/../tools/test-qrx86-execution.py")
  add_test(NAME qrx_compat_boot_provenance_gate
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/../tools/test-compat-boot.py")
endif()

# ARMITHLON 1.4: mature full-instruction Musashi backend (68000 through 68040).
# Explicit opt-in: vendor sources are fetched separately, verified and pinned.
option(QRX_ENABLE_MUSASHI "Enable the pinned external Musashi 68k CPU backend" OFF)
if(QRX_ENABLE_MUSASHI)
  set(QRX_MUSASHI_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/Musashi")
  if(NOT EXISTS "${QRX_MUSASHI_DIR}/m68kcpu.c" OR
     NOT EXISTS "${QRX_MUSASHI_DIR}/m68k_in.c" OR
     NOT EXISTS "${QRX_MUSASHI_DIR}/softfloat/softfloat.c")
    message(FATAL_ERROR "Musashi not fetched. Run ./armithlon full68k-setup first.")
  endif()
  add_executable(qrx_m68kmake "${QRX_MUSASHI_DIR}/m68kmake.c")
  set(QRX_GENERATED_DIR "${CMAKE_CURRENT_BINARY_DIR}/musashi_generated")
  file(MAKE_DIRECTORY "${QRX_GENERATED_DIR}")
  add_custom_command(OUTPUT "${QRX_GENERATED_DIR}/m68kops.c" "${QRX_GENERATED_DIR}/m68kops.h"
    COMMAND qrx_m68kmake "${QRX_GENERATED_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/musashi_patched/m68k_in.c"
    DEPENDS qrx_m68kmake "${CMAKE_CURRENT_BINARY_DIR}/musashi_patched/m68k_in.c"
    COMMENT "Generate pin-verified Motorola 680x0 opcode tables"
    VERBATIM)
  # ARMITHLON 2.7: FSAVE-(An) IDLE-frame fix on a build-tree COPY of the pinned
  # Musashi sources (vendor tree stays pristine for fetch-musashi.sh).
  # Real 68040 FSAVE (An) stores the IDLE frame without adjusting An; upstream
  # Musashi fatalerror()s on this mode, which AROS cpu_detect.S uses to probe
  # the FPU, so the AROS ROM cannot boot without it.
  if(NOT Python3_Interpreter_FOUND)
    message(FATAL_ERROR "Musashi backend needs python3 for the FSAVE build-tree patch.")
  endif()
  set(QRX_MUSASHI_PATCHED_DIR "${CMAKE_CURRENT_BINARY_DIR}/musashi_patched")
  file(MAKE_DIRECTORY "${QRX_MUSASHI_PATCHED_DIR}")
  add_custom_command(OUTPUT "${QRX_MUSASHI_PATCHED_DIR}/m68kcpu.c" "${QRX_MUSASHI_PATCHED_DIR}/m68kfpu.c" "${QRX_MUSASHI_PATCHED_DIR}/m68k_in.c"
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/../tools/patch-musashi-fsave-an.py"
      "${QRX_MUSASHI_DIR}" "${QRX_MUSASHI_PATCHED_DIR}"
    DEPENDS "${QRX_MUSASHI_DIR}/m68kcpu.c" "${QRX_MUSASHI_DIR}/m68kfpu.c" "${QRX_MUSASHI_DIR}/m68k_in.c"
      "${CMAKE_CURRENT_SOURCE_DIR}/../tools/patch-musashi-fsave-an.py"
    COMMENT "Copy pinned Musashi CPU with FSAVE-(An) boot fix"
    VERBATIM)
  add_library(qrx_musashi STATIC "${QRX_MUSASHI_PATCHED_DIR}/m68kcpu.c"
    "${QRX_GENERATED_DIR}/m68kops.c" "${QRX_MUSASHI_DIR}/softfloat/softfloat.c")
  target_include_directories(qrx_musashi PUBLIC "${QRX_MUSASHI_DIR}" "${QRX_GENERATED_DIR}")
  target_compile_definitions(qrx_musashi PRIVATE M68K_INSTRUCTION_HOOK=1 M68K_EMULATE_INT_ACK=1 M68K_EMULATE_ADDRESS_ERROR=1)
  # BSD setjmp saves the signal mask with two syscalls; m68k_execute takes one
  # per time slice.
  if(APPLE)
    target_compile_definitions(qrx_musashi PRIVATE setjmp=_setjmp longjmp=_longjmp)
  endif()
  target_link_libraries(qrx_musashi PUBLIC m)
  add_library(qrx68100_full STATIC full68k/qrx68100_full.c full68k/qrx68100_dual.c full68k/qrx68100_parallel.c full68k/qrx68100_vampire.c full68k/qrx68100_jit.c)
  target_include_directories(qrx68100_full PUBLIC full68k include "${QRX_MUSASHI_DIR}")
  # The JIT reads Musashi's CPU struct, so it shares that library's options.
  set_source_files_properties(full68k/qrx68100_jit.c PROPERTIES COMPILE_DEFINITIONS
    "M68K_INSTRUCTION_HOOK=1;M68K_EMULATE_INT_ACK=1;M68K_EMULATE_ADDRESS_ERROR=1")
  # Core 1 of the 68100: its own copy of Musashi and the JIT with every global renamed,
  # so it runs on a second host thread and core 0 pays nothing for it.
  set(QRX_CORE1_RENAME "${CMAKE_CURRENT_BINARY_DIR}/qrx_core1_rename.h")
  add_custom_command(OUTPUT "${QRX_CORE1_RENAME}"
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/../tools/gen-core1-rename.py"
      "$<TARGET_FILE:qrx_musashi>" "${QRX_CORE1_RENAME}"
    DEPENDS qrx_musashi "${CMAKE_CURRENT_SOURCE_DIR}/../tools/gen-core1-rename.py"
    COMMENT "Generate symbol renames for 68100 core 1" VERBATIM)
  add_custom_target(qrx_core1_rename DEPENDS "${QRX_CORE1_RENAME}")
  add_library(qrx_core1 STATIC full68k/qrx68100_core1.c full68k/qrx68100_jit.c
    "${QRX_MUSASHI_PATCHED_DIR}/m68kcpu.c" "${QRX_GENERATED_DIR}/m68kops.c" "${QRX_MUSASHI_DIR}/softfloat/softfloat.c")
  add_dependencies(qrx_core1 qrx_core1_rename)
  target_include_directories(qrx_core1 PRIVATE full68k include "${QRX_MUSASHI_DIR}" "${QRX_GENERATED_DIR}")
  target_compile_definitions(qrx_core1 PRIVATE M68K_INSTRUCTION_HOOK=1 M68K_EMULATE_INT_ACK=1 M68K_EMULATE_ADDRESS_ERROR=1)
  target_compile_options(qrx_core1 PRIVATE -include "${QRX_CORE1_RENAME}")
  if(APPLE)
    target_compile_definitions(qrx_core1 PRIVATE setjmp=_setjmp longjmp=_longjmp)
  endif()
  target_link_libraries(qrx68100_full PUBLIC qrx68100_core qrx_musashi qrx_core1)
  target_compile_options(qrx68100_full PRIVATE -Wall -Wextra -Wpedantic)
  # Full 68040 QRX68: same HUNK/Exec/DOS HLE as portable interpreter,
  # but the CPU, exceptions, instructions and FPU come from real Musashi.
  # Separated executable because Musashi owns process-global CPU callbacks.
  add_executable(qrx68-musashi-run qrx68/qrx68_main.c qrx68/qrx68_musashi.c)
  target_compile_definitions(qrx68-musashi-run PRIVATE QRX68_MUSASHI_ENABLED=1)
  target_include_directories(qrx68-musashi-run PRIVATE include "${QRX_MUSASHI_DIR}")
  target_link_libraries(qrx68-musashi-run PRIVATE qrx68_hle qrx_musashi)
  target_compile_options(qrx68-musashi-run PRIVATE -Wall -Wextra -Wpedantic)
  add_executable(qrx68-musashi-exceptions tests/qrx68_musashi_exception_tests.c qrx68/qrx68_musashi.c)
  target_include_directories(qrx68-musashi-exceptions PRIVATE include "${QRX_MUSASHI_DIR}")
  target_compile_definitions(qrx68-musashi-exceptions PRIVATE QRX68_MUSASHI_ENABLED=1)
  target_link_libraries(qrx68-musashi-exceptions PRIVATE qrx68_hle qrx_musashi)
  target_compile_options(qrx68-musashi-exceptions PRIVATE -UNDEBUG -Wall -Wextra -Wpedantic)
  add_test(NAME QRX68_REAL_MUSASHI_68040_ILLEGAL_supervisor_RTE_exception
    COMMAND qrx68-musashi-exceptions)
  # The door builds the same x86 interpreter the guest runs, for the host.
  set(QRX86_RUNTIME_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../../../qrx-os-one/qrx-amiga68k-live-v0.20.3.7.4.6.6.22.5.11-amiga-launcher-jit-selftest/x86-runtime-22.5.12")
  file(GLOB QRX86_QMATH_SOURCES "${QRX86_RUNTIME_DIR}/qmath/*.c")
  # as qmath/build-qmath.sh: its own math.h (glibc's clashes with the renamed functions)
  set_source_files_properties(${QRX86_QMATH_SOURCES} PROPERTIES COMPILE_OPTIONS "-w;-std=gnu11;-fno-builtin"
    INCLUDE_DIRECTORIES "${QRX86_RUNTIME_DIR}/qmath/include;${QRX86_RUNTIME_DIR}/qmath")
  if(NOT APPLE)
    # Linux (Raspberry Pi): the GL door runs on EGL with the desktop GL API (Mesa V3D).
    find_library(QRX_EGL_LIB EGL REQUIRED)
    # glvnd's libOpenGL (OpenGL without GLX, so without X11) before libGL: the engine only uses EGL
    find_library(QRX_GL_LIB NAMES OpenGL GL REQUIRED)
    set(QRX_LINUX_GL_LIBS ${QRX_EGL_LIB} ${QRX_GL_LIB} ${CMAKE_DL_LIBS})
    # the host GPU behind Direct3D/Glide (macos/qrx_hostgpu.m on the Mac)
    set(QRX_LINUX_HOSTGPU linux/qrx_hostgpu_gl.c)
    # The window (macos/qrx_aros_window.m on the Mac). kms: straight on the console, no display
    # server and no SDL: KMS/DRM through the kernel's ioctls, evdev, ALSA (linux/qrx_lio.c), the
    # Raspberry Pi appliance. sdl: an SDL2 window on an X11/Wayland desktop.
    set(QRX_LINUX_FRONTEND "kms" CACHE STRING "Linux window: kms (console: KMS/DRM, evdev, ALSA) or sdl (SDL2)")
    if(QRX_LINUX_FRONTEND STREQUAL "kms")
      find_path(QRX_ALSA_INCLUDE alsa/asoundlib.h)
      find_library(QRX_ALSA_LIB asound)
      find_path(QRX_DRM_INCLUDE drm/drm_mode.h)
      if(QRX_ALSA_INCLUDE AND QRX_ALSA_LIB AND QRX_DRM_INCLUDE)
        set(QRX_LINUX_WINDOW linux/qrx_aros_window_kms.c linux/qrx_lio.c)
        set(QRX_LINUX_EC64_WINDOW linux/qrx_ec64_window_kms.c linux/qrx_lio.c)
        set(QRX_LINUX_IO ${QRX_ALSA_LIB} pthread m)
      else()
        message(WARNING "ALSA (libasound2-dev) or the kernel's DRM headers missing: qrx68100_full_run runs headless only")
      endif()
    else()
      find_package(SDL2 CONFIG QUIET)
      if(SDL2_FOUND)
        set(QRX_LINUX_WINDOW linux/qrx_aros_window_sdl.c)
        set(QRX_LINUX_EC64_WINDOW linux/qrx_ec64_window_sdl.c)
        if(TARGET SDL2::SDL2)
          set(QRX_LINUX_IO SDL2::SDL2)
        else()
          set(QRX_LINUX_IO ${SDL2_LIBRARIES})
        endif()
      else()
        message(WARNING "SDL2 not found: qrx68100_full_run runs headless only (apt install libsdl2-dev)")
      endif()
    endif()
  endif()
  add_executable(qrx68100_full_run full68k/full_main.c ${QRX_LINUX_HOSTGPU} full68k/qrx86_door.c full68k/qrx_gl68k.c full68k/qrx_hostapi.c full68k/qrx_hostapi_gl.c full68k/qrx_hostapi_glide.c full68k/qrx_hostapi_d3d.c full68k/qrx_hostapi_vk.c ${QRX86_QMATH_SOURCES})
  target_include_directories(qrx68100_full_run PRIVATE "${QRX86_RUNTIME_DIR}/core")
  set_source_files_properties(full68k/qrx86_door.c PROPERTIES COMPILE_OPTIONS "-w;-std=gnu11")
  target_link_libraries(qrx68100_full_run PRIVATE qrx68100_full ${QRX_LINUX_GL_LIBS})
  if(QRX_LINUX_WINDOW)
    target_sources(qrx68100_full_run PRIVATE ${QRX_LINUX_WINDOW})
    target_compile_definitions(qrx68100_full_run PRIVATE QRX_SDL_FRONTEND)   # "a Linux window is linked", either kind
    target_link_libraries(qrx68100_full_run PRIVATE ${QRX_LINUX_IO})
  endif()
  if(QRX_LINUX_WINDOW AND QRX_LINUX_FRONTEND STREQUAL "kms")
    # the console window without hardware (QRX_LIO_TEST): formats, scaling, evdev keys and mouse
    add_executable(qrx_lio_window_tests tests/lio_window_tests.c ${QRX_LINUX_WINDOW} ${QRX_LINUX_HOSTGPU})
    target_compile_options(qrx_lio_window_tests PRIVATE -UNDEBUG -Wall -Wextra)
    target_link_libraries(qrx_lio_window_tests PRIVATE qrx68100_core ${QRX_LINUX_IO} ${QRX_LINUX_GL_LIBS})
    add_test(NAME linux_console_window_formats_scaling_evdev COMMAND qrx_lio_window_tests)
    set_tests_properties(linux_console_window_formats_scaling_evdev PROPERTIES ENVIRONMENT "QRX_ALSA_DEVICE=null")
  elseif(QRX_LINUX_WINDOW)
    # the window without a display (SDL's offscreen driver): formats, keys, mouse
    add_executable(qrx_sdl_window_tests tests/sdl_window_tests.c ${QRX_LINUX_WINDOW} ${QRX_LINUX_HOSTGPU})
    target_compile_definitions(qrx_sdl_window_tests PRIVATE QRX_SDL_FRONTEND)
    target_compile_options(qrx_sdl_window_tests PRIVATE -UNDEBUG -Wall -Wextra)
    target_link_libraries(qrx_sdl_window_tests PRIVATE qrx68100_core ${QRX_LINUX_IO} ${QRX_LINUX_GL_LIBS})
    add_test(NAME linux_sdl_window_rtg_formats_keys_mouse COMMAND qrx_sdl_window_tests)
    set_tests_properties(linux_sdl_window_rtg_formats_keys_mouse PROPERTIES ENVIRONMENT "SDL_VIDEODRIVER=offscreen;SDL_AUDIODRIVER=dummy")
  endif()
  # Headers for the Vulkan wrapper: brew install vulkan-headers. The driver, MoltenVK, is only
  # looked for at run time.
  find_path(QRX_VULKAN_INCLUDE vulkan/vulkan.h HINTS /opt/homebrew/include /usr/local/include "${CMAKE_CURRENT_SOURCE_DIR}/third_party/Vulkan-Headers/include")
  if(NOT QRX_VULKAN_INCLUDE)
    message(FATAL_ERROR "vulkan/vulkan.h not found: brew install vulkan-headers")
  endif()
  set_source_files_properties(full68k/qrx_hostapi_vk.c PROPERTIES INCLUDE_DIRECTORIES "${QRX_VULKAN_INCLUDE}")
  if(APPLE)
    target_sources(qrx68100_full_run PRIVATE macos/qrx_aros_window.m macos/qrx_keycapture.m macos/qrx_metal_renderer.m macos/qrx_hostgpu.m macos/qrx_midi.m)
    set_source_files_properties(macos/qrx_aros_window.m macos/qrx_keycapture.m macos/qrx_metal_renderer.m macos/qrx_hostgpu.m macos/qrx_midi.m PROPERTIES COMPILE_FLAGS "-fobjc-arc")
    target_include_directories(qrx68100_full_run PRIVATE macos)
    target_link_libraries(qrx68100_full_run PRIVATE ${COCOA_FRAMEWORK} "-framework Metal" "-framework MetalKit" "-framework QuartzCore" "-framework CoreVideo" "-framework AudioToolbox" "-framework OpenGL")
  endif()
  add_executable(qrx68100_cpu_bench full68k/cpu_bench.c)
  target_link_libraries(qrx68100_cpu_bench PRIVATE qrx68100_full)
  add_executable(qrx68100_jit_diff_tests tests/jit_diff_tests.c)
  target_link_libraries(qrx68100_jit_diff_tests PRIVATE qrx68100_full)
  # Reads Musashi's CPU struct for the FPU state, so it shares that library's options.
  target_compile_definitions(qrx68100_jit_diff_tests PRIVATE M68K_INSTRUCTION_HOOK=1 M68K_EMULATE_INT_ACK=1 M68K_EMULATE_ADDRESS_ERROR=1)
  target_compile_options(qrx68100_jit_diff_tests PRIVATE -UNDEBUG -Wall -Wextra)
  add_test(NAME jit_a64_differential_against_musashi COMMAND qrx68100_jit_diff_tests)
  # The test includes qrx86_door.c, which serves the GL door (service 8) from qrx_gl68k.c.
  add_executable(qrx86_jit_tests tests/qrx86_jit_tests.c ${QRX_LINUX_HOSTGPU} full68k/qrx_gl68k.c full68k/qrx_hostapi.c full68k/qrx_hostapi_gl.c full68k/qrx_hostapi_glide.c full68k/qrx_hostapi_d3d.c full68k/qrx_hostapi_vk.c ${QRX86_QMATH_SOURCES})
  target_include_directories(qrx86_jit_tests PRIVATE "${QRX86_RUNTIME_DIR}/core" full68k include)
  target_link_libraries(qrx86_jit_tests PRIVATE qrx68100_full ${QRX_LINUX_GL_LIBS})
  if(APPLE)
    target_link_libraries(qrx86_jit_tests PRIVATE "-framework OpenGL")
  endif()
  target_compile_options(qrx86_jit_tests PRIVATE -w -std=gnu11 -UNDEBUG)
  add_test(NAME qrx86_host_jit_differential_against_interpreter COMMAND qrx86_jit_tests)
  add_executable(qrx68100_core1_tests tests/core1_tests.c)
  target_link_libraries(qrx68100_core1_tests PRIVATE qrx68100_full)
  target_compile_options(qrx68100_core1_tests PRIVATE -UNDEBUG -Wall -Wextra)
  add_test(NAME core1_second_host_thread_atomics_and_faults COMMAND qrx68100_core1_tests)
  # 68100EC64: its 32-bit mode against Musashi's 68040. Musashi with no options the bus needs.
  add_library(qrx_ec64 STATIC full68k/qrx68100ec64.c full68k/qrx68100ec64_jit.c full68k/qrx68100ec64_machine.c
    full68k/qrx_ec64_board.c full68k/qrx_ec64_boot.c full68k/qrx_hostnet.c full68k/qrx_netpolicy.c full68k/qrx_vault.c full68k/qrx_hostctl.c full68k/qrx_ec64_hostfs.c
    full68k/qrx_ggml_door.c full68k/qrx_hash_door.c full68k/qrx_hostenc.c full68k/qrx_ec64_x86door.c full68k/qrx_ec64_x64door.c ${QRX86_QMATH_SOURCES}
    full68k/qrx_hostapi.c full68k/qrx_hostapi_gl.c full68k/qrx_hostapi_glide.c full68k/qrx_hostapi_d3d.c full68k/qrx_hostapi_vk.c)
  # service 17's graphics APIs draw on the host GPU: EGL/Mesa on Linux (V3D on the Pi), Metal on the Mac
  if(APPLE)
    target_sources(qrx_ec64 PRIVATE macos/qrx_hostgpu.m)
    set_source_files_properties(macos/qrx_hostgpu.m TARGET_DIRECTORY qrx_ec64 PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    target_link_libraries(qrx_ec64 PUBLIC "-framework Metal" "-framework QuartzCore")
  else()
    target_sources(qrx_ec64 PRIVATE ${QRX_LINUX_HOSTGPU})
  endif()
  # service 16: H.264 for PawCast on the host's libavcodec (hardware encoders where there are some)
  find_package(PkgConfig QUIET)
  if(PkgConfig_FOUND)
    pkg_check_modules(QRX_LIBAVCODEC QUIET IMPORTED_TARGET libavcodec libavutil)
  endif()
  if(QRX_LIBAVCODEC_FOUND)
    target_compile_definitions(qrx_ec64 PRIVATE QRX_HOSTENC=1)
    target_link_libraries(qrx_ec64 PUBLIC PkgConfig::QRX_LIBAVCODEC)
    message(STATUS "68100EC64: video encoding on the host (service 16) with libavcodec ${QRX_LIBAVCODEC_libavcodec_VERSION}")
  else()
    message(STATUS "68100EC64: no libavcodec, no host video encoding (service 16)")
  endif()
  target_include_directories(qrx_ec64 PUBLIC include)
  # service 17: the interpreter (and on AArch64 the door's JIT) of the x86 runtime, built for the host
  target_include_directories(qrx_ec64 PRIVATE "${QRX86_RUNTIME_DIR}/core" full68k "${QRX_VULKAN_INCLUDE}")
  set_source_files_properties(full68k/qrx_ec64_x86door.c TARGET_DIRECTORY qrx_ec64 PROPERTIES COMPILE_OPTIONS "-w;-std=gnu11")
  # service 21: the x86-64 core (qrx-x64, qrx-win64) built for the host, on AArch64 with its x86-64 JIT
  set_source_files_properties(full68k/qrx_ec64_x64door.c TARGET_DIRECTORY qrx_ec64 PROPERTIES COMPILE_OPTIONS "-w;-std=gnu11")
  target_link_libraries(qrx_ec64 PUBLIC ${QRX_VAULT_CRYPTO})
  target_link_libraries(qrx_ec64 PUBLIC m)   # the FPU: sqrt, nearbyint
  # service 18: QRXPPC's interpreter (tools/qrxppc), built for the host, runs QRXOS4's PowerPC code
  set(QRX_PPC_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../../../tools/qrxppc")
  # service 19: QRXOS3's 68k code on the 68100EC64's 32-bit mode, on the host
  target_sources(qrx_ec64 PRIVATE full68k/qrx_ec64_m68kdoor.c)
  target_sources(qrx_ec64 PRIVATE full68k/qrx_ec64_ppcdoor.c "${QRX_PPC_DIR}/qrx_ppc.c" "${QRX_PPC_DIR}/qrx_ppc_fpu.c"
    "${QRX_PPC_DIR}/qrx_ppc_a64.c")
  target_include_directories(qrx_ec64 PRIVATE "${QRX_PPC_DIR}")
  set_source_files_properties(full68k/qrx_ec64_ppcdoor.c "${QRX_PPC_DIR}/qrx_ppc.c" "${QRX_PPC_DIR}/qrx_ppc_fpu.c"
    "${QRX_PPC_DIR}/qrx_ppc_a64.c" TARGET_DIRECTORY qrx_ec64 PROPERTIES COMPILE_OPTIONS "-w;-std=gnu11")
  # the board's GL service (HOST_CALL service 8)
  target_sources(qrx_ec64 PRIVATE full68k/qrx_gl68k.c full68k/qrx_gl3.c)
  # generated code with unused locals; built without -Wall -Wextra elsewhere too
  set_source_files_properties(full68k/qrx_gl68k.c full68k/qrx_gl3.c TARGET_DIRECTORY qrx_ec64 PROPERTIES COMPILE_OPTIONS "-w")
  if(APPLE)
    target_link_libraries(qrx_ec64 PUBLIC "-framework OpenGL")
  else()
    target_link_libraries(qrx_ec64 PUBLIC ${QRX_LINUX_GL_LIBS})
  endif()
  # service 20: QuickDraw 3D and RAVE for Executor's Mac programs, Quesa on the host GPU (needs the patched
  # Quesa tree of tools/qd3d/build.sh; without it the board answers no QD3D feature)
  set(QRX_QUESA_DIR "" CACHE PATH "patched Quesa tree for the QuickDraw 3D door (service 20)")
  if(QRX_QUESA_DIR AND NOT APPLE)
    enable_language(CXX)
    set(QD3D_TESTS OFF CACHE BOOL "" FORCE)
    set(QUESA_DIR "${QRX_QUESA_DIR}" CACHE PATH "" FORCE)
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
    add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../../../../tools/qd3d" qd3d)
    set(QRX_QD3D_SRC "${CMAKE_CURRENT_SOURCE_DIR}/../../../../tools/executor/qd3d")
    add_library(qrx_qd3d_door STATIC "${QRX_QD3D_SRC}/qrx_qd3d_generated.cpp"
      "${QRX_QD3D_SRC}/qrx_qd3d_quesa.cpp" "${QRX_QD3D_SRC}/qrx_qd3d_host.cpp")
    target_compile_features(qrx_qd3d_door PRIVATE cxx_std_17)
    target_compile_options(qrx_qd3d_door PRIVATE -w)
    target_link_libraries(qrx_qd3d_door PUBLIC quesa pthread)
    target_link_libraries(qrx_ec64 PUBLIC qrx_qd3d_door)
    target_compile_definitions(qrx_ec64 PRIVATE QRX_HAVE_QD3D=1)
    add_executable(qrx_qd3d_door_tests "${QRX_QD3D_SRC}/test_door.cpp")
    target_link_libraries(qrx_qd3d_door_tests PRIVATE qrx_qd3d_door ${QRX_LINUX_GL_LIBS})
    add_test(NAME qd3d_door_renders_a_triangle COMMAND qrx_qd3d_door_tests)
    message(STATUS "68100EC64: QuickDraw 3D door (service 20) with Quesa from ${QRX_QUESA_DIR}")
  endif()
  target_compile_options(qrx_ec64 PRIVATE -Wall -Wextra)
  # the GL 3.3 door against the host's OpenGL (skipped where there is no 3.3 core context)
  add_executable(qrx_gl3_tests tests/gl3_tests.c)
  target_link_libraries(qrx_gl3_tests PRIVATE qrx_ec64)
  target_compile_options(qrx_gl3_tests PRIVATE -UNDEBUG)
  add_test(NAME gl3_door_draws_with_a_core_context COMMAND qrx_gl3_tests)
  add_executable(qrx_gles_tests tests/gles_tests.c)
  target_link_libraries(qrx_gles_tests PRIVATE qrx_ec64)
  target_compile_options(qrx_gles_tests PRIVATE -UNDEBUG)
  add_test(NAME gl3_door_draws_with_an_es_context COMMAND qrx_gles_tests)
  set_tests_properties(gl3_door_draws_with_an_es_context PROPERTIES SKIP_RETURN_CODE 77)
  set_tests_properties(gl3_door_draws_with_a_core_context PROPERTIES SKIP_RETURN_CODE 77)
  if(CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64|ARM64|x86_64|AMD64")   # the long-mode JIT: AArch64, and x86-64 lifted from it
    add_executable(qrx_ec64_jit_tests tests/ec64_jit_tests.c)
    target_link_libraries(qrx_ec64_jit_tests PRIVATE qrx_ec64)
    add_test(NAME ec64_jit_against_interpreter COMMAND qrx_ec64_jit_tests 3000)
  endif()
  add_executable(qrx_ec64_diff_tests tests/ec64_diff_tests.c)
  target_include_directories(qrx_ec64_diff_tests PRIVATE "${QRX_MUSASHI_DIR}")
  target_link_libraries(qrx_ec64_diff_tests PRIVATE qrx_ec64 qrx_musashi)
  target_compile_options(qrx_ec64_diff_tests PRIVATE -UNDEBUG -Wall -Wextra)
  add_test(NAME ec64_32bit_mode_against_musashi_68040 COMMAND qrx_ec64_diff_tests)
  add_executable(qrx_ec64_tests tests/ec64_tests.c)
  target_link_libraries(qrx_ec64_tests PRIVATE qrx_ec64 pthread)
  target_compile_options(qrx_ec64_tests PRIVATE -UNDEBUG -Wall -Wextra)
  add_test(NAME ec64_long_mode_above_4gb_and_two_cores COMMAND qrx_ec64_tests)
  add_executable(qrx_ec64_fpu_tests tests/ec64_fpu_tests.c)
  target_link_libraries(qrx_ec64_fpu_tests PRIVATE qrx_ec64 m)
  target_compile_options(qrx_ec64_fpu_tests PRIVATE -UNDEBUG -Wall -Wextra)
  add_test(NAME ec64_fpu_double_precision COMMAND qrx_ec64_fpu_tests)
  add_executable(qrx_ec64_fpu881_tests tests/ec64_fpu881_tests.c)
  target_link_libraries(qrx_ec64_fpu881_tests PRIVATE qrx_ec64 m)
  target_compile_options(qrx_ec64_fpu881_tests PRIVATE -UNDEBUG -Wall -Wextra)
  add_test(NAME ec64_fpu_68881_32bit_mode COMMAND qrx_ec64_fpu881_tests)
  add_executable(qrx_ec64_ammx_tests tests/ec64_ammx_tests.c)
  target_link_libraries(qrx_ec64_ammx_tests PRIVATE qrx_ec64)
  target_compile_options(qrx_ec64_ammx_tests PRIVATE -UNDEBUG -Wall -Wextra)
  add_test(NAME ec64_ammx_68080_32bit_mode COMMAND qrx_ec64_ammx_tests)
  # SpiderMonkey's m68k64 encoder (tools/armithlon/spidermonkey/jit-m68k64) against the interpreter
  enable_language(CXX)
  add_executable(qrx_ec64_encoding_tests tests/ec64_encoding_tests.cpp)
  target_link_libraries(qrx_ec64_encoding_tests PRIVATE qrx_ec64)
  target_compile_options(qrx_ec64_encoding_tests PRIVATE -UNDEBUG -Wall -Wextra -std=c++17)
  add_test(NAME ec64_spidermonkey_encoder COMMAND qrx_ec64_encoding_tests)
  # The 64-bit QRX OS One: AROS on the 68100EC64, headless or in a Mac window. qrx68100_full_run
  # (the 32-bit QRX OS One) does not link any of it.
  if(APPLE)
    add_executable(qrx_ec64_run full68k/qrx_ec64_main.c macos/qrx_ec64_window.m macos/qrx_keycapture.m)
    target_link_libraries(qrx_ec64_run PRIVATE qrx_ec64 pthread ${COCOA_FRAMEWORK} "-framework AudioToolbox")
    set_source_files_properties(macos/qrx_ec64_window.m macos/qrx_keycapture.m PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
  else()
    add_executable(qrx_ec64_run full68k/qrx_ec64_main.c)
    target_link_libraries(qrx_ec64_run PRIVATE qrx_ec64 pthread)
    if(QRX_LINUX_EC64_WINDOW)
      # the window on Linux (the Raspberry Pi console, or SDL2 with QRX_LINUX_FRONTEND=sdl)
      target_sources(qrx_ec64_run PRIVATE ${QRX_LINUX_EC64_WINDOW})
      target_compile_definitions(qrx_ec64_run PRIVATE QRX_SDL_FRONTEND)
      target_link_libraries(qrx_ec64_run PRIVATE ${QRX_LINUX_IO})
      if(QRX_LINUX_FRONTEND STREQUAL "kms")
        add_executable(qrx_ec64_window_tests tests/ec64_lio_window_tests.c ${QRX_LINUX_EC64_WINDOW})
        set(QRX_EC64_WINDOW_TEST_ENV "QRX_ALSA_DEVICE=null")
      else()
        add_executable(qrx_ec64_window_tests tests/ec64_window_tests.c ${QRX_LINUX_EC64_WINDOW})
        set(QRX_EC64_WINDOW_TEST_ENV "SDL_VIDEODRIVER=offscreen;SDL_AUDIODRIVER=dummy")
      endif()
      target_compile_options(qrx_ec64_window_tests PRIVATE -UNDEBUG -Wall -Wextra)
      target_link_libraries(qrx_ec64_window_tests PRIVATE qrx_ec64 pthread ${QRX_LINUX_IO})
      add_test(NAME linux_ec64_window_console_framebuffer_keys_mouse COMMAND qrx_ec64_window_tests)
      set_tests_properties(linux_ec64_window_console_framebuffer_keys_mouse PROPERTIES ENVIRONMENT "${QRX_EC64_WINDOW_TEST_ENV}")
    endif()
  endif()
  target_compile_options(qrx_ec64_run PRIVATE -Wall -Wextra)
  set(QRX_REFERENCE_BOOT_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/../../../../tools/armithlon/aros-qrx/boot/qrxboot.c")
  if(EXISTS "${QRX_REFERENCE_BOOT_SOURCE}")
    add_executable(qrxboot EXCLUDE_FROM_ALL "${QRX_REFERENCE_BOOT_SOURCE}")
    target_link_libraries(qrxboot PRIVATE qrx_ec64 Threads::Threads)
  endif()
  add_executable(qrx_ec64_m68kdoor_tests tests/ec64_m68kdoor_tests.c)
  target_link_libraries(qrx_ec64_m68kdoor_tests PRIVATE qrx_ec64)
  target_include_directories(qrx_ec64_m68kdoor_tests PRIVATE "${QRX_PPC_DIR}")
  target_compile_options(qrx_ec64_m68kdoor_tests PRIVATE -UNDEBUG -Wall -Wextra)
  add_test(NAME ec64_m68k_door_runs_qrxos3_code_to_the_magic_window COMMAND qrx_ec64_m68kdoor_tests)
  add_executable(qrx_ec64_x86door_tests tests/ec64_x86door_tests.c)
  target_link_libraries(qrx_ec64_x86door_tests PRIVATE qrx_ec64)
  target_compile_options(qrx_ec64_x86door_tests PRIVATE -UNDEBUG -Wall -Wextra)
  add_test(NAME ec64_x86_door_runs_guest_x86_code_and_sees_guest_writes COMMAND qrx_ec64_x86door_tests)
  add_executable(qrx_ec64_x64door_tests tests/ec64_x64door_tests.c)
  target_link_libraries(qrx_ec64_x64door_tests PRIVATE qrx_ec64)
  target_include_directories(qrx_ec64_x64door_tests PRIVATE "${QRX86_RUNTIME_DIR}/core")
  target_compile_options(qrx_ec64_x64door_tests PRIVATE -UNDEBUG -Wall -Wextra)
  add_test(NAME ec64_x64_door_runs_guest_x86_64_code_and_sees_guest_writes COMMAND qrx_ec64_x64door_tests)
  add_executable(qrx_hash_door_tests tests/hash_door_tests.c)
  target_link_libraries(qrx_hash_door_tests PRIVATE qrx_ec64)
  target_compile_options(qrx_hash_door_tests PRIVATE -UNDEBUG -Wall -Wextra)
  add_test(NAME ec64_hash_door_md5_sha1_sha256_sha512 COMMAND qrx_hash_door_tests)
  add_executable(qrx_ec64_board_tests tests/ec64_board_tests.c)
  target_link_libraries(qrx_ec64_board_tests PRIVATE qrx_ec64 pthread)
  target_compile_options(qrx_ec64_board_tests PRIVATE -UNDEBUG -Wall -Wextra)
  add_test(NAME ec64_board_devices_and_console_queue COMMAND qrx_ec64_board_tests)
  add_executable(qrx_hostnet_tests tests/hostnet_tests.c full68k/qrx_hostnet.c full68k/qrx_netpolicy.c full68k/qrx_vault.c)
  target_include_directories(qrx_hostnet_tests PRIVATE include)
  target_link_libraries(qrx_hostnet_tests PRIVATE ${QRX_VAULT_CRYPTO} Threads::Threads)
  add_executable(qrx_vault_tests tests/vault_tests.c full68k/qrx_vault.c)
  target_include_directories(qrx_vault_tests PRIVATE include)
  target_link_libraries(qrx_vault_tests PRIVATE ${QRX_VAULT_CRYPTO} Threads::Threads)
  target_compile_options(qrx_vault_tests PRIVATE -UNDEBUG -Wall -Wextra)
  if(QRX_VAULT_CRYPTO)   # without OpenSSL 3.5 there are no users to test
    add_test(NAME vault_users_admin_xts_argon2id_mlkem COMMAND qrx_vault_tests)
  endif()
  target_compile_options(qrx_hostnet_tests PRIVATE -UNDEBUG -Wall -Wextra)
  add_test(NAME winsock_host_sockets_tcp_udp_errors COMMAND qrx_hostnet_tests)
  add_executable(qrx68100_full_tests full68k/full_tests.c)
  target_link_libraries(qrx68100_full_tests PRIVATE qrx68100_full)
  target_compile_options(qrx68100_full_tests PRIVATE -UNDEBUG -Wall -Wextra -Wpedantic)
  add_test(NAME full_68k_cpu_boot_monitor_and_memory_bus COMMAND qrx68100_full_tests)
  add_executable(qrx68100_dual_demo full68k/dual_demo.c)
  target_link_libraries(qrx68100_dual_demo PRIVATE qrx68100_full)
  add_executable(qrx68100_parallel_bench full68k/parallel_bench.c)
  target_link_libraries(qrx68100_parallel_bench PRIVATE qrx68100_full)
  add_executable(qrx68100_dual_real_tests full68k/dual_real_tests.c)
  target_link_libraries(qrx68100_dual_real_tests PRIVATE qrx68100_full)
  target_compile_options(qrx68100_dual_real_tests PRIVATE -UNDEBUG -Wall -Wextra -Wpedantic)
  add_test(NAME dual_040_real_independent_cores_and_coherent_jit COMMAND qrx68100_dual_real_tests)
endif()

# Local hermetic regression of the new host bus; intentionally a mock CPU,
# clearly separated from the actual Musashi ISA tests above.
add_library(qrx_full_bus_mock STATIC full68k/qrx68100_full.c full68k/qrx68100_dual.c full68k/qrx68100_parallel.c full68k/qrx68100_vampire.c tests/musashi_stub/m68k_stub.c)
target_include_directories(qrx_full_bus_mock PUBLIC full68k include PRIVATE tests/musashi_stub)
target_link_libraries(qrx_full_bus_mock PUBLIC qrx68100_core)
add_executable(qrx_full_bus_mock_tests tests/full68k_bus_mock_tests.c)
target_link_libraries(qrx_full_bus_mock_tests PRIVATE qrx_full_bus_mock)
target_compile_options(qrx_full_bus_mock_tests PRIVATE -UNDEBUG -Wall -Wextra -Wpedantic)
add_test(NAME qrx_full68k_host_bus_mock_NO_CPU_EXECUTION COMMAND qrx_full_bus_mock_tests)

add_executable(qrx68100_dual_mock_tests tests/dual_mock_tests.c)
target_include_directories(qrx68100_dual_mock_tests PRIVATE tests/musashi_stub)
target_link_libraries(qrx68100_dual_mock_tests PRIVATE qrx_full_bus_mock)
target_compile_options(qrx68100_dual_mock_tests PRIVATE -UNDEBUG -Wall -Wextra -Wpedantic)
add_test(NAME dual_68040_compat_and_jit_coherence_MOCK COMMAND qrx68100_dual_mock_tests)

# ARMITHLON 1.6: two real host pthread workers; native A64 JIT when available,
# C fallback when not. This tests LOOP semantics with a mock Musashi context,
# not full 68040 parallel execution or a guest OS boot.
find_package(Threads REQUIRED)
target_link_libraries(qrx_full_bus_mock PUBLIC Threads::Threads)
if(TARGET qrx68100_full)
  target_link_libraries(qrx68100_full PUBLIC Threads::Threads)
endif()
add_executable(qrx68100_parallel_fast_tests tests/parallel_fast_tests.c)
target_include_directories(qrx68100_parallel_fast_tests PRIVATE tests/musashi_stub)
target_link_libraries(qrx68100_parallel_fast_tests PRIVATE qrx_full_bus_mock)
target_compile_options(qrx68100_parallel_fast_tests PRIVATE -UNDEBUG -Wall -Wextra -Wpedantic)
add_test(NAME QRX68100_two_host_thread_native_fast_path_MOCK_68k COMMAND qrx68100_parallel_fast_tests)

# ARMITHLON 1.7: Vampire-inspired QRX-only 64-bit SIMD and functional JIT L1.
# This test uses a Musashi stub: it does not prove 68080 opcode or 040 FPU ISA.
add_executable(qrx68100_vampire_mock_tests tests/vampire_mock_tests.c)
target_include_directories(qrx68100_vampire_mock_tests PRIVATE tests/musashi_stub)
target_link_libraries(qrx68100_vampire_mock_tests PRIVATE qrx_full_bus_mock)
target_compile_options(qrx68100_vampire_mock_tests PRIVATE -UNDEBUG -Wall -Wextra -Wpedantic)
add_test(NAME QRX68100_Vampire_inspired_cache_vector64_and_legacy_MOCK COMMAND qrx68100_vampire_mock_tests)

add_executable(qrx68100_vampire_microbench full68k/vampire_bench.c)
target_include_directories(qrx68100_vampire_microbench PRIVATE tests/musashi_stub)
target_link_libraries(qrx68100_vampire_microbench PRIVATE qrx_full_bus_mock)
target_compile_options(qrx68100_vampire_microbench PRIVATE -Wall -Wextra -Wpedantic)

# ARMITHLON 1.8: self-contained bootable 68k guest firmware and isolated QRXFS disk.
# This is a real CPU-executed 68k shell (limited instruction subset), not AROS.
add_executable(qrx68100_boot_shell bootshell/qrx_bootshell_main.c)
target_link_libraries(qrx68100_boot_shell PRIVATE qrx68100_core)
target_compile_options(qrx68100_boot_shell PRIVATE -Wall -Wextra -Wpedantic)
add_executable(qrx68100_boot_shell_tests tests/boot_shell_tests.c)
target_link_libraries(qrx68100_boot_shell_tests PRIVATE qrx68100_core)
target_compile_options(qrx68100_boot_shell_tests PRIVATE -UNDEBUG -Wall -Wextra -Wpedantic)
add_test(NAME QRX68100_real_68k_boot_shell_and_persistent_QRXFS COMMAND qrx68100_boot_shell_tests)
if(QRX_ENABLE_MUSASHI)
  add_executable(qrx68100_boot_shell_full bootshell/qrx_bootshell_main.c)
  target_compile_definitions(qrx68100_boot_shell_full PRIVATE QRX_BOOT_USE_MUSASHI=1)
  target_link_libraries(qrx68100_boot_shell_full PRIVATE qrx68100_full)
  target_compile_options(qrx68100_boot_shell_full PRIVATE -Wall -Wextra -Wpedantic)
endif()

# v1.9: interpreter dispatch used by the native host integration and by the
# QRXDesktop launch profile. AROS runs its own QRX-C launcher; this host-side
# program is not an Exec/DOS replacement or a full native guest application.
add_library(qrx_app_router STATIC launcher/qrx_app.c)
target_include_directories(qrx_app_router PUBLIC launcher)
target_compile_options(qrx_app_router PRIVATE -Wall -Wextra -Wpedantic)
add_executable(qrx-app launcher/qrx_app_main.c)
target_link_libraries(qrx-app PRIVATE qrx_app_router)
add_executable(qrx_app_router_tests tests/app_router_tests.c)
target_link_libraries(qrx_app_router_tests PRIVATE qrx_app_router)
target_compile_options(qrx_app_router_tests PRIVATE -Wall -Wextra -Wpedantic -UNDEBUG)
add_test(NAME qrx_pe32_elf32_hunk_qex_binary_signature_launcher COMMAND qrx_app_router_tests)
add_executable(qrx_block_device_tests tests/block_device_tests.c)
target_link_libraries(qrx_block_device_tests PRIVATE qrx68100_core)
target_compile_options(qrx_block_device_tests PRIVATE -Wall -Wextra -Wpedantic -UNDEBUG)
add_test(NAME qrx_native_board_block_sector_dma_and_safe_persistence COMMAND qrx_block_device_tests)
if(QRX_ENABLE_MUSASHI AND Python3_Interpreter_FOUND)
  add_test(NAME REAL_MUSASHI_040_boot_QEX_and_two_core_worker
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/../tools/test-full68k-boot19.py"
    $<TARGET_FILE:qrx68100_boot_shell_full>)
endif()
if(Python3_Interpreter_FOUND)
  add_test(NAME qrx_existing_AROS_QRXDesktop_safe_doubleclick_source_patch
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/../tools/test-qrxdesktop-patch19.py")
endif()

# ARMITHLON 2.0: real shared-host-directory controller, not a disk image.
add_executable(qrx_hostfs_tests tests/hostfs_tests.c)
target_link_libraries(qrx_hostfs_tests PRIVATE qrx68100_core)
target_compile_options(qrx_hostfs_tests PRIVATE -UNDEBUG -Wall -Wextra -Wpedantic)
add_test(NAME qrx_HOST_directory_volume_MMIO_DMA_and_confinement COMMAND qrx_hostfs_tests)
# Portable scheduling primitive for an AROS SMP adapter. Not integrated with
# Exec.library's own task switching, so the test is explicitly labeled.
add_library(qrx_smp_ready STATIC bsp/qrx_smp_ready.c)
target_include_directories(qrx_smp_ready PUBLIC include)
add_executable(qrx_smp_ready_tests tests/smp_ready_tests.c)
target_link_libraries(qrx_smp_ready_tests PRIVATE qrx_smp_ready Threads::Threads)
target_compile_options(qrx_smp_ready_tests PRIVATE -UNDEBUG -Wall -Wextra -Wpedantic)
add_test(NAME QRX_SMP_shared_ready_queue_affinity_parallel_host_NO_AROS_EXEC COMMAND qrx_smp_ready_tests)

if(Python3_Interpreter_FOUND)
  add_test(NAME QRX68100_boot_host_directory_no_IMG_READWRITE_and_guest_QEX
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/../tools/test-hostfs-boot20.py"
    $<TARGET_FILE:qrx68100_boot_shell>)
endif()
add_executable(qrx_hostfs_upper_alias_mock_tests tests/hostfs_fullalias_mock_tests.c)
target_include_directories(qrx_hostfs_upper_alias_mock_tests PRIVATE full68k include)
target_link_libraries(qrx_hostfs_upper_alias_mock_tests PRIVATE qrx_full_bus_mock)
target_compile_options(qrx_hostfs_upper_alias_mock_tests PRIVATE -UNDEBUG -Wall -Wextra -Wpedantic)
add_test(NAME QRX68040_FF000800_hostfs_alias_and_DMA_CPU_MOCK COMMAND qrx_hostfs_upper_alias_mock_tests)

# 2.1: sparse host-backed RAM up to the 32-bit guest address ceiling;
# no fake physical memory beyond the 68040 address bus.
add_executable(qrx_memory_tests tests/memory_tests.c)
target_link_libraries(qrx_memory_tests PRIVATE qrx68100_core)
target_compile_options(qrx_memory_tests PRIVATE -UNDEBUG -Wall -Wextra -Wpedantic)
add_test(NAME QRX68100_host_quarter_ram_sparse_128MiB_32bit_bus COMMAND qrx_memory_tests)
add_executable(qrx_hunk_loader_tests tests/hunk_loader_tests.c)
target_link_libraries(qrx_hunk_loader_tests PRIVATE qrx68100_core)
target_compile_options(qrx_hunk_loader_tests PRIVATE -UNDEBUG -Wall -Wextra -Wpedantic)
add_test(NAME AmigaOS3_AROS68k_HUNK_CODE_DATA_RELOC32_strict_loader COMMAND qrx_hunk_loader_tests)

if(Python3_Interpreter_FOUND)
  add_test(NAME AmigaOS3_real_Kickstart_FS_UAE_compatibility_profile_configuration
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/../tools/test-amigaos3-profile21.py")
endif()

if(Python3_Interpreter_FOUND)
  add_test(NAME QRX68100_actual_guest_Amiga_HUNK_HOST_launch_96MiB
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/../tools/test-hunk-boot21.py"
      $<TARGET_FILE:qrx68100_boot_shell>)
endif()

add_executable(qrx_large_mem_040_mock_tests tests/large_mem_040_mock_tests.c)
target_link_libraries(qrx_large_mem_040_mock_tests PRIVATE qrx_full_bus_mock)
target_include_directories(qrx_large_mem_040_mock_tests PRIVATE full68k include tests/musashi_stub)
target_compile_options(qrx_large_mem_040_mock_tests PRIVATE -UNDEBUG -Wall -Wextra -Wpedantic)
add_test(NAME QRX68040_128MiB_RAM_Kickstart_ROM_protection_AND_MOCK_CPU COMMAND qrx_large_mem_040_mock_tests)

if(Python3_Interpreter_FOUND AND NOT APPLE)
  add_test(NAME QRX_user_workstation_auto_RAM_HOST_readonly_no_IMG
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/../tools/test-workstation21.py")
endif()

# ARMITHLON 2.2: isolated AmigaOS 3.x HUNK + Exec/DOS HLE compatibility layer.
# The portable fallback executes a limited 68k ISA; the optional Musashi CPU
# integration remains separate. Do NOT present it as a complete OS environment.
add_library(qrx68_hle STATIC qrx68/qrx68_hle.c)
target_include_directories(qrx68_hle PUBLIC include)
target_link_libraries(qrx68_hle PUBLIC qrx68100_core)
target_compile_options(qrx68_hle PRIVATE -Wall -Wextra -Wpedantic)
add_executable(qrx68-run qrx68/qrx68_main.c)
target_link_libraries(qrx68-run PRIVATE qrx68_hle)
target_compile_options(qrx68-run PRIVATE -Wall -Wextra -Wpedantic)
if(Python3_Interpreter_FOUND)
  add_test(NAME QRX68_QRXDesktop_2_4_patch_compatibility_and_source_guard
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/../tools/test-qrxdesktop-qrx68-24.py")
  add_test(NAME QRX68_AROS_guest_installer_non_destructive
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/../tools/test-qrx68-aros-install24.py")
endif()
# QRX68/1 transport runs a REAL portable HUNK as an isolated host process.
# No AROS guest claims: separate AROS SDK/FS-UAE integration test is required.
if(Python3_Interpreter_FOUND)
  add_test(NAME QRX68_guest_to_host_bridge_real_HUNK_and_GUI_snapshot
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/../tools/test-qrx68-bridge24.py"
      $<TARGET_FILE:qrx68-run>)
endif()
add_executable(qrx68_hle_tests tests/qrx68_hle_tests.c)
target_link_libraries(qrx68_hle_tests PRIVATE qrx68_hle)
target_compile_options(qrx68_hle_tests PRIVATE -Wall -Wextra -Wpedantic -UNDEBUG)
add_test(NAME QRX68_real_HUNK_Exec_DOS_library_vector_HLE_AND_shared_files COMMAND qrx68_hle_tests)
if(Python3_Interpreter_FOUND)
  add_test(NAME QRX68_host_application_router_dispatches_real_HUNK_to_isolated_HLE
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/../tools/test-qrx68-route.py"
      $<TARGET_FILE:qrx-app> $<TARGET_FILE:qrx68-run>)
endif()
if(Python3_Interpreter_FOUND)
  add_test(NAME QRX68_amigaos_HUNK_batch_compatibility_failsafe_scanner
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/../tools/test-qrx68-compat-scan.py"
      $<TARGET_FILE:qrx68-run>)
endif()

# ARMITHLON 2.3: real 68k HUNK -> opt-in Intuition/graphics drawing subset.
# The fast portable tests work offline; genuine 040 tests register ONLY after
# pinned third-party Musashi is present and QRX_ENABLE_MUSASHI=ON.
if(Python3_Interpreter_FOUND)
  add_test(NAME QRX68_Amiga_HUNK_Intuition_graphics_HLE_guest_pixel_proof
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/../tools/test-qrx68-gui23.py"
      $<TARGET_FILE:qrx68-run> "${CMAKE_CURRENT_SOURCE_DIR}/../data/qrx68/QRX68-GUI.hunk")
  if(QRX_ENABLE_MUSASHI)
    add_test(NAME QRX68_REAL_MUSASHI_68040_HUNK_Exec_DOS_Intuition_graphics
      COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/../tools/test-qrx68-musashi23.py"
        $<TARGET_FILE:qrx68-musashi-run>
        "${CMAKE_CURRENT_SOURCE_DIR}/../data/qrx68/QRX68-Hello.hunk"
        "${CMAKE_CURRENT_SOURCE_DIR}/../data/qrx68/QRX68-GUI.hunk")
  endif()
endif()
# ABI compile/link regression with an explicit NONEXECUTING Musashi stub.
# This test is necessary for portable CI but is NOT a CPU or FPU execution test.
add_executable(qrx68_musashi_abi_linkcheck qrx68/qrx68_main.c
  qrx68/qrx68_musashi.c tests/musashi_qrx68_api_stub/m68k.c)
target_include_directories(qrx68_musashi_abi_linkcheck PRIVATE include
  tests/musashi_qrx68_api_stub)
target_compile_definitions(qrx68_musashi_abi_linkcheck PRIVATE QRX68_MUSASHI_ENABLED=1)
target_link_libraries(qrx68_musashi_abi_linkcheck PRIVATE qrx68_hle)
target_compile_options(qrx68_musashi_abi_linkcheck PRIVATE -Wall -Wextra -Wpedantic)
add_test(NAME QRX68_Musashi_68040_integration_COMPILE_LINK_ONLY_STUB
  COMMAND qrx68_musashi_abi_linkcheck --help)
if(Python3_Interpreter_FOUND)
  add_test(NAME QRX68_AMIGA_68k_Intuition_graphics_to_native_Q86F_GPU_packet
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/../tools/test-qrx68-metal23.py"
      $<TARGET_FILE:qrx68-run> "${CMAKE_CURRENT_SOURCE_DIR}/../data/qrx68/QRX68-GUI.hunk")
endif()

if(Python3_Interpreter_FOUND)
  add_test(NAME QRXDesktop_6_6_20_existing_UI_HUNK_compat_ToolType_optin_patch
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/../tools/test-qrxdesktop-qrx68-23.py")
endif()
add_executable(qrx68_hunk_large_tests tests/qrx68_hunk_large_tests.c)
target_link_libraries(qrx68_hunk_large_tests PRIVATE qrx68_hle)
target_compile_options(qrx68_hunk_large_tests PRIVATE -UNDEBUG -Wall -Wextra -Wpedantic)
add_test(NAME QRX68_large_Amiga_HUNK_96KiB_heap_guard_no_program_overlap COMMAND qrx68_hunk_large_tests)

# ARMITHLON 2.5: real portable HUNK IDCMP event loop + live QRX68/2 transport.
if(Python3_Interpreter_FOUND)
  add_test(NAME QRX68_2_live_IDCMP_mouse_redraw_close_concurrent_HUNK
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/../tools/test-qrx68-live25.py"
      $<TARGET_FILE:qrx68-run>)
endif()

# 2.6: Real library-vector ABI tests for signals, ports, gadgets, window z-order.
add_executable(qrx68_compat26_tests tests/qrx68_workbench_compat26.c)
target_link_libraries(qrx68_compat26_tests PRIVATE qrx68_hle)
target_compile_options(qrx68_compat26_tests PRIVATE -Wall -Wextra -Wpedantic -UNDEBUG)
add_test(NAME QRX68_26_Exec_signals_ports_Intuition_gadget_menu_layered_windows
         COMMAND qrx68_compat26_tests)
