cmake_minimum_required(VERSION 3.21)
project(mayo_renderer LANGUAGES C CXX)

# Experimental, GPL-3.0-only: links Mayonnaise. Not part of the BSD-3-Clause
# reconstruction in the parent directory.
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT MAYONNAISE_SOURCE_DIR)
    message(FATAL_ERROR "Set -DMAYONNAISE_SOURCE_DIR=/path/to/mayonnaise")
endif()

set(MAYONNAISE_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(MAYONNAISE_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(MAYONNAISE_USE_SYSTEM_DEPS ON CACHE BOOL "" FORCE)
add_subdirectory(${MAYONNAISE_SOURCE_DIR} ${CMAKE_BINARY_DIR}/mayonnaise)

find_package(Freetype REQUIRED)
find_package(Fontconfig REQUIRED)

add_library(mayo_renderer STATIC
    src/canvas.cpp
    src/scene.cpp
)
target_include_directories(mayo_renderer PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(mayo_renderer PUBLIC Freetype::Freetype Fontconfig::Fontconfig)

add_executable(mayo-renderer-demo src/demo.cpp)
target_link_libraries(mayo-renderer-demo PRIVATE mayo_renderer mayonnaise::mayonnaise)

add_executable(mayo-canvas-test tests/canvas_test.cpp)
target_link_libraries(mayo-canvas-test PRIVATE mayo_renderer)

# The preload bridge: implements the toolkit's Canvas2D ABI with this renderer
# and forwards the toolkit's TextLayout setters so their text can be drawn by
# the renderer too. It is loaded before libcutefish-toolkit.so.1, which still
# owns the window, the event loop and the final image blit.
set(TOOLKIT_SRC "" CACHE PATH "checkout of cutefish-toolkit (public headers)")
set(TOOLKIT_LIB "" CACHE PATH "directory of libcutefish-toolkit.so.1")
if(TOOLKIT_SRC AND TOOLKIT_LIB)
    add_library(mayo-ui-bridge SHARED mayo-bridge/src/bridge.cpp)
    target_include_directories(mayo-ui-bridge PRIVATE ${TOOLKIT_SRC}/src)
    # The dependency makes the toolkit available while the preloaded bridge is
    # relocated; all its calls still resolve to the bridge at run time.
    target_link_libraries(mayo-ui-bridge PRIVATE mayo_renderer
        ${TOOLKIT_LIB}/libcutefish-toolkit.so.1
        ${TOOLKIT_LIB}/libcutefish-toolkit-base.so.1)
endif()
