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

set(LZO_FIXTURE ${CMAKE_SOURCE_DIR}/fixtures/ac2-1.0.1/lzo1x_decompress_safe.bin)
set(LZO_FIXTURE_ADDR 0x0015c1c0)
set(LZO_VECTORS ${CMAKE_SOURCE_DIR}/tests/lzo/vectors)

# The translator.
find_package(zydis REQUIRED)
# Homebrew's Zydis config links "Zycore" by bare name, so locate it explicitly.
find_library(ZYCORE_LIBRARY Zycore REQUIRED)
get_filename_component(ZYCORE_LIBDIR ${ZYCORE_LIBRARY} DIRECTORY)
add_executable(scimitar-recomp recomp/src/main.cpp)
target_link_directories(scimitar-recomp PRIVATE ${ZYCORE_LIBDIR})
target_link_libraries(scimitar-recomp PRIVATE Zydis::Zydis)

# Recompile the LZO fixture and test it against the original code's results.
set(LZO_GEN ${CMAKE_BINARY_DIR}/gen/lzo1x_decompress_safe.cpp)
add_custom_command(
    OUTPUT ${LZO_GEN}
    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/gen
    COMMAND scimitar-recomp --bin ${LZO_FIXTURE} --addr ${LZO_FIXTURE_ADDR}
            --name lzo1x_decompress_safe --out ${LZO_GEN}
    DEPENDS scimitar-recomp ${LZO_FIXTURE}
    COMMENT "Recompiling lzo1x_decompress_safe")
add_executable(lzo_recomp_test tests/lzo/recomp_test.cpp ${LZO_GEN})
target_link_libraries(lzo_recomp_test PRIVATE scimitar_runtime)
add_test(NAME lzo_recomp COMMAND lzo_recomp_test ${LZO_VECTORS}
         ${LZO_VECTORS}/oracle-lzo2.01.tsv)

# Oracle: runs the original x86 fixture in Unicorn (optional dependency).
find_package(PkgConfig)
if(PkgConfig_FOUND)
    pkg_check_modules(UNICORN IMPORTED_TARGET unicorn)
endif()
if(UNICORN_FOUND)
    add_executable(lzo_oracle tests/lzo/oracle_unicorn.cpp)
    target_link_libraries(lzo_oracle PRIVATE PkgConfig::UNICORN)
    add_test(NAME lzo_oracle COMMAND lzo_oracle ${LZO_FIXTURE} ${LZO_FIXTURE_ADDR}
             ${LZO_VECTORS} ${CMAKE_BINARY_DIR}/lzo_oracle_results.tsv)
endif()

# Regenerates tests/lzo/vectors from liblzo2 (optional; vectors are committed).
find_library(LZO2_LIBRARY lzo2)
find_path(LZO2_INCLUDE_DIR lzo/lzo1x.h)
if(LZO2_LIBRARY AND LZO2_INCLUDE_DIR)
    add_executable(lzo_gen_vectors tests/lzo/gen_vectors.c)
    target_include_directories(lzo_gen_vectors PRIVATE ${LZO2_INCLUDE_DIR})
    target_link_libraries(lzo_gen_vectors PRIVATE ${LZO2_LIBRARY})
endif()
