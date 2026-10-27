# The AC2 port for iOS and the iOS Simulator (included by the top CMakeLists
# when CMAKE_SYSTEM_NAME is iOS). The translator runs on the Mac: the game's
# C++ comes from a Mac build with SCIMITAR_FULL_IMAGE=ON (SCIMITAR_GEN_DIR).
# See games/ac2/ios/README.md.

set(SCIMITAR_GEN_DIR "${CMAKE_SOURCE_DIR}/build/gen/full"
    CACHE PATH "The translated game (gen/full of a Mac build with SCIMITAR_FULL_IMAGE=ON)")
file(GLOB AC2_GEN_SOURCES "${SCIMITAR_GEN_DIR}/ac2_*.cpp")
if(NOT AC2_GEN_SOURCES)
    message(FATAL_ERROR "No translated game in ${SCIMITAR_GEN_DIR}: build the Mac port first "
                        "(SCIMITAR_FULL_IMAGE=ON) or set SCIMITAR_GEN_DIR")
endif()

set(AC2_BUNDLE_ID "local.scimitar.ac2" CACHE STRING "The app's bundle identifier")

add_library(scimitar_macho STATIC recomp/src/macho.cpp)
target_include_directories(scimitar_macho PUBLIC recomp/src)

add_library(scimitar_runtime STATIC ${SCIMITAR_RUNTIME_SOURCES})
target_include_directories(scimitar_runtime PUBLIC runtime/include)
target_link_libraries(scimitar_runtime PUBLIC scimitar_macho)

add_library(scimitar_arb_msl STATIC platform/src/arb_msl.cpp)
target_include_directories(scimitar_arb_msl PUBLIC platform/include)

# No desktop OpenGL: the GL imports all go to the Metal backend (opengl_metal.cpp).
# No FFmpeg build for iOS yet, so the game skips its videos.
add_library(scimitar_platform STATIC ${SCIMITAR_PLATFORM_SOURCES} ${SCIMITAR_METAL_SOURCES}
            platform/src/opengl_metal.cpp)
target_include_directories(scimitar_platform PUBLIC platform/include)
set_source_files_properties(${SCIMITAR_METAL_SOURCES} PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
target_link_libraries(scimitar_platform PUBLIC scimitar_runtime scimitar_arb_msl
    "-framework CoreFoundation" "-framework Foundation" "-framework CoreGraphics"
    "-framework AudioToolbox" "-framework Metal" "-framework QuartzCore")

add_library(ac2_full STATIC ${AC2_GEN_SOURCES})
target_link_libraries(ac2_full PUBLIC scimitar_runtime)
set(SCIMITAR_GEN_OPT "-O2" CACHE STRING "Optimization flags for the translated game code")
separate_arguments(SCIMITAR_GEN_OPT_LIST UNIX_COMMAND "${SCIMITAR_GEN_OPT}")
set_source_files_properties(${AC2_GEN_SOURCES} PROPERTIES COMPILE_OPTIONS "${SCIMITAR_GEN_OPT_LIST}")

add_executable(ac2 MACOSX_BUNDLE games/common/main.cpp games/common/overrides.cpp games/ac2/game.cpp
               games/ac2/native_math.cpp games/ac2/pc_data.cpp
               games/common/shell_ios.mm games/common/shell_common.mm)
target_include_directories(ac2 PRIVATE games/common)
set_source_files_properties(games/common/shell_ios.mm games/common/shell_common.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
if(CMAKE_OSX_SYSROOT MATCHES "[Ss]imulator")
    set(AC2_PLATFORM iPhoneSimulator)
else()
    set(AC2_PLATFORM iPhoneOS)
endif()
configure_file(games/ac2/ios/Info.plist.in ${CMAKE_BINARY_DIR}/Info.plist @ONLY)
set_target_properties(ac2 PROPERTIES MACOSX_BUNDLE_INFO_PLIST ${CMAKE_BINARY_DIR}/Info.plist
                                     OUTPUT_NAME ac2)
target_link_libraries(ac2 PRIVATE scimitar_platform
    "-framework UIKit" "-framework GameController" "-framework AVFAudio"
    "LINKER:-force_load,$<TARGET_FILE:ac2_full>"
    "LINKER:-force_load,$<TARGET_FILE:scimitar_platform>")
add_dependencies(ac2 ac2_full)

# Signing: ad hoc for the Simulator; a device build takes an identity and a
# provisioning profile (AC2_SIGN_IDENTITY, AC2_PROFILE) and the entitlements
# for the guest's 4 GB address space and its memory (ac2.entitlements).
set(AC2_SIGN_IDENTITY "-" CACHE STRING "codesign identity (- for ad hoc, the Simulator)")
set(AC2_PROFILE "" CACHE FILEPATH "Provisioning profile (.mobileprovision) for a device build")
set(AC2_TEAM_ID "" CACHE STRING "Developer team for a device build: fills in ac2.entitlements.in")
set(AC2_ENTITLEMENTS "" CACHE FILEPATH "Entitlements for a device build (default: ac2.entitlements.in with AC2_TEAM_ID)")
set(AC2_SIGN_ARGS --force --sign "${AC2_SIGN_IDENTITY}")
if(AC2_TEAM_ID AND NOT AC2_ENTITLEMENTS)
    configure_file(games/ac2/ios/ac2.entitlements.in ${CMAKE_BINARY_DIR}/ac2.entitlements @ONLY)
    list(APPEND AC2_SIGN_ARGS --entitlements "${CMAKE_BINARY_DIR}/ac2.entitlements")
elseif(AC2_ENTITLEMENTS)
    list(APPEND AC2_SIGN_ARGS --entitlements "${AC2_ENTITLEMENTS}")
endif()
add_custom_command(TARGET ac2 POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E $<IF:$<BOOL:${AC2_PROFILE}>,copy,true>
            "${AC2_PROFILE}" "$<TARGET_BUNDLE_DIR:ac2>/embedded.mobileprovision"
    COMMAND codesign ${AC2_SIGN_ARGS} "$<TARGET_BUNDLE_DIR:ac2>"
    COMMENT "Signing ac2.app"
    VERBATIM)
