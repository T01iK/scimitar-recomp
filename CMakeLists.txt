cmake_minimum_required(VERSION 3.20)
project(scimitar_recomp LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Floating-point results must match the original x86 code bit for bit.
add_compile_options(-ffp-contract=off)

enable_testing()

add_library(scimitar_runtime STATIC runtime/src/guest_memory.cpp)
target_include_directories(scimitar_runtime PUBLIC runtime/include)

add_executable(guest_memory_test tests/runtime/guest_memory_test.cpp)
target_link_libraries(guest_memory_test PRIVATE scimitar_runtime)
add_test(NAME guest_memory COMMAND guest_memory_test)

# Regenerates tests/lzo/vectors from liblzo2 (optional; vectors are committed).
find_library(LZO2_LIBRARY lzo2)
find_path(LZO2_INCLUDE_DIR lzo/lzo1x.h)
if(LZO2_LIBRARY AND LZO2_INCLUDE_DIR)
    add_executable(lzo_gen_vectors tests/lzo/gen_vectors.c)
    target_include_directories(lzo_gen_vectors PRIVATE ${LZO2_INCLUDE_DIR})
    target_link_libraries(lzo_gen_vectors PRIVATE ${LZO2_LIBRARY})
endif()
