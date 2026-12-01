cmake_minimum_required(VERSION 3.20)
project(swarmalator LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

include(FetchContent)
set(FETCHCONTENT_QUIET OFF)

# --- raylib, built against OpenGL 4.3 so rlgl exposes compute shaders + SSBOs ---
set(OPENGL_VERSION "4.3" CACHE STRING "" FORCE)
set(BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(BUILD_GAMES OFF CACHE BOOL "" FORCE)
FetchContent_Declare(raylib
  GIT_REPOSITORY https://github.com/raysan5/raylib.git
  GIT_TAG 5.5
  GIT_SHALLOW TRUE)

# --- raygui (header-only immediate-mode UI) ---
FetchContent_Declare(raygui
  GIT_REPOSITORY https://github.com/raysan5/raygui.git
  GIT_TAG 4.0
  GIT_SHALLOW TRUE)

FetchContent_MakeAvailable(raylib raygui)

# Runtime data compiled into the executable (Phase 5: a single self-contained .exe).
# Names are looked up with FindEmbedded("shaders/step.comp") etc.; see src/embedded.h.
set(EMBED_FILES
  shaders/step.comp
  shaders/reduce.comp
  shaders/points.vert
  shaders/points.frag
  assets/fonts/DejaVuSans.ttf
  assets/fonts/DejaVuSans-Bold.ttf
  assets/fonts/DejaVuSansMono.ttf
  assets/icon.png)
set(EMBED_ABS "")
foreach(f IN LISTS EMBED_FILES)
  list(APPEND EMBED_ABS ${CMAKE_SOURCE_DIR}/${f})
endforeach()
string(REPLACE ";" "," EMBED_ARG "${EMBED_FILES}")
add_custom_command(
  OUTPUT ${CMAKE_BINARY_DIR}/embedded_files.cpp
  COMMAND ${CMAKE_COMMAND} -DOUT=${CMAKE_BINARY_DIR}/embedded_files.cpp -DROOT=${CMAKE_SOURCE_DIR}
          -DFILES=${EMBED_ARG} -P ${CMAKE_SOURCE_DIR}/cmake/embed.cmake
  DEPENDS ${EMBED_ABS} ${CMAKE_SOURCE_DIR}/cmake/embed.cmake
  COMMENT "Embedding shaders, fonts and icon"
  VERBATIM)

set(APP_SOURCES src/main.cpp src/sim_cpu.cpp src/sim_gpu.cpp src/ui.cpp src/saved.cpp ${CMAKE_BINARY_DIR}/embedded_files.cpp)
if(WIN32)
  # .exe icon; the resource name GLFW_ICON also makes GLFW use it for the window and taskbar
  enable_language(RC)
  file(WRITE ${CMAKE_BINARY_DIR}/app.rc "GLFW_ICON ICON \"${CMAKE_SOURCE_DIR}/assets/icon.ico\"\n")
  list(APPEND APP_SOURCES ${CMAKE_BINARY_DIR}/app.rc)
endif()
add_executable(swarmalator ${APP_SOURCES})
target_include_directories(swarmalator PRIVATE ${CMAKE_SOURCE_DIR}/src)
# raygui header, and raylib's src/ for external/glad.h (raw GL calls: glMemoryBarrier, queries, draws)
target_include_directories(swarmalator SYSTEM PRIVATE ${raygui_SOURCE_DIR}/src ${raylib_SOURCE_DIR}/src)
find_package(Threads REQUIRED)  # --sweep-K runs K values in parallel
target_link_libraries(swarmalator PRIVATE raylib Threads::Threads)

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(swarmalator PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wextra>)
endif()

if(WIN32)
  # Single self-contained .exe, no console window in Release, no MinGW DLLs to ship
  if(MINGW)
    target_link_options(swarmalator PRIVATE -static -static-libgcc -static-libstdc++)
    if(CMAKE_BUILD_TYPE STREQUAL "Release")
      target_link_options(swarmalator PRIVATE -s)  # strip symbols from the shipped .exe
    endif()
  endif()
  if(CMAKE_BUILD_TYPE STREQUAL "Release")
    set_target_properties(swarmalator PROPERTIES WIN32_EXECUTABLE ON)
    if(MSVC)
      target_link_options(swarmalator PRIVATE /ENTRY:mainCRTStartup)
    endif()
  endif()
endif()
