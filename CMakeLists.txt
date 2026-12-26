cmake_minimum_required(VERSION 3.16)

# For a CMake project that does not use libnima. In your CMakeLists.txt:
#
#   add_subdirectory(osal)
#   add_subdirectory(fingerprint-r308)
#   target_link_libraries(${CMAKE_PROJECT_NAME} nimaltd::r308)
#
# INTERFACE on purpose, the same kind of target libnima writes: r308.c is
# compiled as part of your own target, so it finds main.h and the HAL with your
# include paths and defines. The host tests are a project of their own, in test/.

add_library(r308_lib INTERFACE)
add_library(nimaltd::r308 ALIAS r308_lib)

target_sources(r308_lib INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/src/r308.c)
target_include_directories(r308_lib INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_features(r308_lib INTERFACE c_std_11)

# r308 waits and locks through osal. Add it to the build as well, with
# add_subdirectory(osal), before or after this one.
target_link_libraries(r308_lib INTERFACE nimaltd::osal)
