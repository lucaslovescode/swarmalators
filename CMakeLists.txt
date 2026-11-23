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

add_executable(swarmalator src/main.cpp src/sim_cpu.cpp src/sim_gpu.cpp src/ui.cpp)
# raygui header, and raylib's src/ for external/glad.h (raw GL calls: glMemoryBarrier, queries, draws)
target_include_directories(swarmalator SYSTEM PRIVATE ${raygui_SOURCE_DIR}/src ${raylib_SOURCE_DIR}/src)
target_link_libraries(swarmalator PRIVATE raylib)

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(swarmalator PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wextra>)
endif()

# Shaders and assets (fonts) are loaded at runtime from next to the executable. A separate
# always-run target (not a POST_BUILD step), so editing a shader alone still updates the copy.
add_custom_target(copy_runtime_files ALL
  COMMAND ${CMAKE_COMMAND} -E copy_directory
          ${CMAKE_SOURCE_DIR}/shaders $<TARGET_FILE_DIR:swarmalator>/shaders
  COMMAND ${CMAKE_COMMAND} -E copy_directory
          ${CMAKE_SOURCE_DIR}/assets $<TARGET_FILE_DIR:swarmalator>/assets
  COMMENT "Copying shaders/ and assets/ next to the executable")
add_dependencies(swarmalator copy_runtime_files)

if(WIN32)
  # Single self-contained .exe, no console window in Release, no MinGW DLLs to ship
  if(MINGW)
    target_link_options(swarmalator PRIVATE -static -static-libgcc -static-libstdc++)
  endif()
  if(CMAKE_BUILD_TYPE STREQUAL "Release")
    set_target_properties(swarmalator PROPERTIES WIN32_EXECUTABLE ON)
    if(MSVC)
      target_link_options(swarmalator PRIVATE /ENTRY:mainCRTStartup)
    endif()
  endif()
endif()
