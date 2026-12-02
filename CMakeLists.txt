cmake_minimum_required(VERSION 3.24)
project(SpellHue VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Skyrim 1.7.x needs the maintained CommonLibSSE-NG (alandtse). The old vcpkg port (3.5.3) cannot
# read the 1.7 Address Library, which is what produced "failed to open address library file".
include(FetchContent)
FetchContent_Declare(CommonLibSSE
    GIT_REPOSITORY https://github.com/alandtse/CommonLibSSE-NG.git
    GIT_TAG v13.1.0)
set(BUILD_TESTS OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(CommonLibSSE)

# some versions only define add_commonlibsse_plugin in a cmake helper file; load it if needed
if(NOT COMMAND add_commonlibsse_plugin)
    file(GLOB_RECURSE _clib_helpers "${commonlibsse_SOURCE_DIR}/cmake/*.cmake")
    foreach(_f ${_clib_helpers})
        include(${_f})
    endforeach()
endif()

file(GLOB SRC_FILES CONFIGURE_DEPENDS src/*.cpp src/*.h)

add_commonlibsse_plugin(${PROJECT_NAME}
    AUTHOR "you"
    USE_ADDRESS_LIBRARY
    SOURCES ${SRC_FILES})

target_precompile_headers(${PROJECT_NAME} PRIVATE src/PCH.h)
target_include_directories(${PROJECT_NAME} PRIVATE src)
target_compile_options(${PROJECT_NAME} PRIVATE /utf-8)
