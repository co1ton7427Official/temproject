cmake_minimum_required(VERSION 3.20)

project("TEM_Project"
    VERSION 0.0
)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake/")

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")

if(WIN32)
    message(STATUS "using 32bit build for TLD")
    add_definitions(-DWINDOWS_IGNORE_PACKING_MISMATCH -DWIN32 -D_WIN32 -DSYSTEM_NAME="Windows -DRAKSAMP_CLIENT")

    # Plugin-SDK and cryptlib are both built with the static CRT (/MT),
    # so build everything else the same way (this is what the old "/MD -> /MT"
    # string replacement was trying to do).
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

    set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} /D _MBCS")
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} /D _MBCS")

    add_compile_options("$<$<C_COMPILER_ID:MSVC>:/utf-8>")
    add_compile_options("$<$<CXX_COMPILER_ID:MSVC>:/utf-8>")

    add_compile_options("$<$<C_COMPILER_ID:MSVC>:/utf-8>")
    add_compile_options("$<$<CXX_COMPILER_ID:MSVC>:/utf-8>")
else ()
    message(FATAL_ERROR "TLD CAN ONLY BE BUILT UNDER WIN32")
endif ()

# ---------------------------------------------------------------------------
# SA-MP version support (runtime switchable via version.ini)
#
# SAMP-API bakes per-version memory offsets in as compile-time constants, and
# struct layouts differ between revisions, so a single binary cannot serve
# several SA-MP versions at once.
#
# Instead of picking one version at build time, we build ALL supported versions
# as separate "core" DLLs and ship a thin loader (TEM_Project.asi) that reads
# version.ini at startup and loads the matching core. Changing version.ini then
# only needs a game restart — no rebuild, no manual file swapping.
# ---------------------------------------------------------------------------
set(TLD_VERSION_INI "${CMAKE_CURRENT_SOURCE_DIR}/version.ini")

# version id | sampapi namespace | netgame id | extra compile definitions (comma separated,
# so CMake's list expansion does not split the entry)
#
# Capability flags mirror what each SAMP-API revision actually exposes:
#   HAS_GETAT        CPlayerPool::GetAt(id)
#   HAS_ISNPC        CPlayerPool::IsNPC(id)
#   HAS_LOCALINFO    CPlayerPool::m_localInfo (CPlayerInfo with m_nId/m_szName)
#   HAS_ISINVEHICLE  CPed::IsInVehicle()
# Only 0.3.7-R1 provides all four; 0.3.DL falls back to m_pObject[] etc.
#
# Only the two versions actually used are built. Add more entries here if a
# third revision is ever needed (the loader picks them up automatically).
set(TLD_KNOWN_VERSIONS
    "0.3.7-R1|v037r1|4057|TLD_SAMP_HAS_GETAT,TLD_SAMP_HAS_ISNPC,TLD_SAMP_HAS_LOCALINFO,TLD_SAMP_HAS_ISINVEHICLE"
    "0.3.DL-1|v03dl|4062|DL_BUILD"
)

# Optional: restrict the build to a subset of versions to cut build time.
# e.g. -DTLD_BUILD_VERSIONS="0.3.7-R1;0.3.DL-1"
set(TLD_BUILD_VERSIONS "" CACHE STRING
    "Semicolon-separated SA-MP versions to build (empty = all supported)")

message(STATUS "Building SA-MP cores: ${TLD_BUILD_VERSIONS}")

include(FetchContent)
FetchContent_Declare(
    ktsignal
    GIT_REPOSITORY https://github.com/kin4stat/ktsignal.git
    GIT_TAG f08a19d9a00ad5284871bf44178d835da7b26ebf
)
FetchContent_Declare(
    kthook
    GIT_REPOSITORY https://github.com/kin4stat/kthook.git
    GIT_TAG 21ca70481273d1efcc98ca49063178e46277009b
)

# Prefer the locally vendored copies in _deps/ when they exist, so the project
# can be configured without git/network access.
foreach(tld_dep ktsignal kthook)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/_deps/${tld_dep}/CMakeLists.txt")
        string(TOUPPER "${tld_dep}" tld_dep_upper)
        set(FETCHCONTENT_SOURCE_DIR_${tld_dep_upper} "${CMAKE_CURRENT_SOURCE_DIR}/_deps/${tld_dep}"
            CACHE PATH "Local copy of ${tld_dep}")
    endif()
endforeach()

FetchContent_MakeAvailable(ktsignal kthook)

file(GLOB_RECURSE SRC_FILES
    "${PROJECT_SOURCE_DIR}/src/*.h"
    "${PROJECT_SOURCE_DIR}/src/*.cpp"
)

add_subdirectory(lib)
find_package(PluginSDK REQUIRED gtasa)

# ---------------------------------------------------------------------------
# Source layout
#
# src/loader/*  -> TEM_Project.asi (version dispatcher, no SAMP-API dependency)
# everything else -> per-version core DLLs
# ---------------------------------------------------------------------------
file(GLOB_RECURSE TLD_CORE_SOURCES CONFIGURE_DEPENDS
    "${PROJECT_SOURCE_DIR}/src/*.cpp"
)
file(GLOB_RECURSE TLD_LOADER_SOURCES CONFIGURE_DEPENDS
    "${PROJECT_SOURCE_DIR}/src/loader/*.cpp"
)

# Drop the loader sources from the core list.
list(REMOVE_ITEM TLD_CORE_SOURCES ${TLD_LOADER_SOURCES})

set(TLD_COMMON_LIBS
    sampapi
    kthook
    RakNet
    rakhook
    nlohmann_json
    d3d9
    d3dx9
    glm
    imgui
    PluginSDK::gtasa
    cryptlib
)

# Shared setup applied to every target (include dirs, DXSDK, CRT).
function(tld_configure_common target)
    target_compile_features(${target} PRIVATE cxx_std_23)
    set_target_properties(${target} PROPERTIES
        CXX_STANDARD 23
        CXX_EXTENSIONS off
    )
    target_include_directories(${target} PRIVATE "${PROJECT_SOURCE_DIR}/src")
    target_include_directories(${target} PUBLIC "${PROJECT_SOURCE_DIR}/lib/httplib")
    target_include_directories(${target} PUBLIC "${PROJECT_SOURCE_DIR}/lib/cryptopp/include")
    target_link_directories(${target} PUBLIC "${PROJECT_SOURCE_DIR}/lib/cryptopp/lib")

    if(NOT "${DXSDK_DIR}" STREQUAL "")
        target_include_directories(${target} PUBLIC ${DXSDK_DIR}/Include)
        target_link_directories(${target} PUBLIC ${DXSDK_DIR}/Lib/x86)
    elseif(NOT "$ENV{DXSDK_DIR}" STREQUAL "")
        target_include_directories(${target} PUBLIC $ENV{DXSDK_DIR}/Include)
        target_link_directories(${target} PUBLIC $ENV{DXSDK_DIR}/Lib/x86)
    endif()
endfunction()

# ---------------------------------------------------------------------------
# 1) The loader: TEM_Project.asi
#
# Deliberately has no SAMP-API / plugin-SDK dependency: it only reads
# version.ini and LoadLibrary()s the matching core.
# ---------------------------------------------------------------------------
add_library(${PROJECT_NAME} SHARED ${TLD_LOADER_SOURCES})
tld_configure_common(${PROJECT_NAME})
set_target_properties(${PROJECT_NAME} PROPERTIES
    OUTPUT_NAME ${PROJECT_NAME}
    SUFFIX ".asi"
)
target_link_libraries(${PROJECT_NAME} PRIVATE kernel32)
target_compile_definitions(${PROJECT_NAME} PRIVATE TLD_LOADER_BUILD)

# ---------------------------------------------------------------------------
# 2) One core DLL per supported SA-MP version
# ---------------------------------------------------------------------------
set(TLD_CORE_TARGETS "")

foreach(_entry ${TLD_KNOWN_VERSIONS})
    string(REPLACE "|" ";" _parts "${_entry}")
    list(GET _parts 0 _ver)
    list(GET _parts 1 _ns)
    list(GET _parts 2 _netgame)
    list(GET _parts 3 _defs)

    if(TLD_BUILD_VERSIONS)
        if(NOT _ver IN_LIST TLD_BUILD_VERSIONS)
            continue()
        endif()
    endif()

    # Target names cannot contain dots, so sanitise for the CMake target while
    # keeping the real version string for the output file.
    string(REPLACE "." "_" _ver_id "${_ver}")
    string(REPLACE "-" "_" _ver_id "${_ver_id}")
    set(_target "TEM_Project_core_${_ver_id}")

    add_library(${_target} SHARED ${TLD_CORE_SOURCES})
    tld_configure_common(${_target})
    target_link_libraries(${_target} PRIVATE ${TLD_COMMON_LIBS})

    target_compile_definitions(${_target} PRIVATE
        TLD_SAMP_VERSION="${_ver}"
        TLD_SAMP_NETGAME=${_netgame}
        TLD_SAMP_NS_ID=${_ns}
    )
    if(_defs)
        # Stored comma separated so the entry survives CMake list expansion.
        string(REPLACE "," ";" _def_list "${_defs}")
        target_compile_definitions(${_target} PRIVATE ${_def_list})
    endif()

    set_target_properties(${_target} PROPERTIES
        OUTPUT_NAME "TEM_Project_core_${_ver}"
        SUFFIX ".dll"
        PREFIX ""
    )

    list(APPEND TLD_CORE_TARGETS ${_target})
    message(STATUS "  core: ${_ver} -> sampapi::${_ns} (${_target})")
endforeach()

if(NOT TLD_CORE_TARGETS)
    message(FATAL_ERROR "No SA-MP cores selected; check TLD_BUILD_VERSIONS.")
endif()

# Make the loader build after (and depend on) all cores so a plain
# `cmake --build` produces a complete, runnable set.
add_dependencies(${PROJECT_NAME} ${TLD_CORE_TARGETS})

# ---------------------------------------------------------------------------
# 3) Runtime assets + deployment
# ---------------------------------------------------------------------------
set(TLD_RUNTIME_ASSETS
    "${PROJECT_SOURCE_DIR}/resource/data.bin"
    "${PROJECT_SOURCE_DIR}/resource/imgui.ini"
    "${PROJECT_SOURCE_DIR}/resource/bg.png"
    "${PROJECT_SOURCE_DIR}/resource/bg2.png"
    "${PROJECT_SOURCE_DIR}/resource/bg3.png"
    "${PROJECT_SOURCE_DIR}/resource/font.ttf"
    "${PROJECT_SOURCE_DIR}/resource/nickname.txt"
    "${PROJECT_SOURCE_DIR}/resource/proxy.txt"
    "${PROJECT_SOURCE_DIR}/version.ini"
)

# Artwork lives in its own IMG subfolder of the data directory, so users can drop
# in replacement images without touching the rest of the files.
set(TLD_IMAGE_ASSETS
    "${PROJECT_SOURCE_DIR}/resource/IMG/temproject.png"
    "${PROJECT_SOURCE_DIR}/resource/IMG/temproject_original.png"
)

set(TLD_PLUGIN_DATA_DIR "$<TARGET_FILE_DIR:${PROJECT_NAME}>/TEM_Project")

# Copy every core next to the loader: the loader resolves cores relative to its
# own directory, so they must sit beside TEM_Project.asi.
set(TLD_CORE_OUTPUT_FILES "")
foreach(_target ${TLD_CORE_TARGETS})
    list(APPEND TLD_CORE_OUTPUT_FILES "$<TARGET_FILE:${_target}>")
endforeach()

add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "${TLD_PLUGIN_DATA_DIR}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${TLD_PLUGIN_DATA_DIR}/IMG"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        ${TLD_RUNTIME_ASSETS}
        "${TLD_PLUGIN_DATA_DIR}"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        ${TLD_IMAGE_ASSETS}
        "${TLD_PLUGIN_DATA_DIR}/IMG"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        ${TLD_CORE_OUTPUT_FILES}
        "$<TARGET_FILE_DIR:${PROJECT_NAME}>"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${TLD_VERSION_INI}"
        "$<TARGET_FILE_DIR:${PROJECT_NAME}>/version.ini"
    COMMENT "Staging loader, SA-MP cores and runtime resources"
    VERBATIM
)

# Optionally deploy beside the game executable.
set(TLD_GAME_DIR "D:/Game/GTA San Andreas" CACHE PATH
    "GTA San Andreas directory the built plugin is copied to")
if(EXISTS "${TLD_GAME_DIR}")
    add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy
            "$<TARGET_FILE:${PROJECT_NAME}>"
            "${TLD_GAME_DIR}/$<TARGET_FILE_NAME:${PROJECT_NAME}>"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${TLD_CORE_OUTPUT_FILES}
            "${TLD_GAME_DIR}"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${TLD_VERSION_INI}"
            "${TLD_GAME_DIR}/version.ini"
        COMMAND ${CMAKE_COMMAND} -E make_directory
            "${TLD_GAME_DIR}/TEM_Project"
        COMMAND ${CMAKE_COMMAND} -E make_directory
            "${TLD_GAME_DIR}/TEM_Project/IMG"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${TLD_RUNTIME_ASSETS}
            "${TLD_GAME_DIR}/TEM_Project"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${TLD_IMAGE_ASSETS}
            "${TLD_GAME_DIR}/TEM_Project/IMG"
        COMMENT "Deploying loader, cores and resources to ${TLD_GAME_DIR}"
        VERBATIM
    )
else()
    message(STATUS "TLD_GAME_DIR '${TLD_GAME_DIR}' does not exist, skipping post-build copy")
endif()
