cmake_minimum_required(VERSION 3.27)
project(doki_theme CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# ---------------------------------------------------------------------------
# IDA SDK via ida-cmake (https://github.com/allthingsida/ida-cmake), which is
# embedded in the official HexRaysSA/ida-sdk under $IDASDK/ida-cmake.
# Requires the IDASDK environment variable to point at the SDK root.
# ---------------------------------------------------------------------------
if(NOT DEFINED ENV{IDASDK})
    message(FATAL_ERROR "IDASDK environment variable is not set. Point it at the IDA SDK root.")
endif()

include($ENV{IDASDK}/ida-cmake/bootstrap.cmake)
find_package(idasdk REQUIRED)

# ida-cmake derives the Windows library folder as
# lib/x64_win_vc_64, while some IDA SDK distributions ship the same import
# libraries under lib/x64_win_64. Point the imported target at the existing
# folder instead of failing with LNK1181.
if(WIN32 AND MSVC)
    set(_doki_ida_lib_vc "$ENV{IDASDK}/lib/x64_win_vc_64/ida.lib")
    set(_doki_ida_lib_alt "$ENV{IDASDK}/lib/x64_win_64/ida.lib")
    if(NOT EXISTS "${_doki_ida_lib_vc}" AND EXISTS "${_doki_ida_lib_alt}")
        get_target_property(_doki_ida_libs idasdk::plugin INTERFACE_LINK_LIBRARIES)
        if(_doki_ida_libs)
            set(_doki_ida_libs_fixed "")
            foreach(_lib IN LISTS _doki_ida_libs)
                if(_lib MATCHES "x64_win_vc_64" AND _lib MATCHES "ida\\.lib$")
                    list(APPEND _doki_ida_libs_fixed "${_doki_ida_lib_alt}")
                else()
                    list(APPEND _doki_ida_libs_fixed "${_lib}")
                endif()
            endforeach()
            set_property(TARGET idasdk::plugin PROPERTY
                         INTERFACE_LINK_LIBRARIES "${_doki_ida_libs_fixed}")
            message(STATUS "Using IDA SDK library: ${_doki_ida_lib_alt}")
        endif()
    endif()
endif()

set(DOKI_VERSION "1.0.0")

# ---------------------------------------------------------------------------
# Sources. Phase 1 is just the skeleton; later phases append to DOKI_SOURCES.
# ---------------------------------------------------------------------------
set(DOKI_SOURCES
    src/plugin.cpp
    src/doki/theme.cpp
    src/doki/registry.cpp
    src/doki/paths.cpp
    src/doki/color.cpp
    src/doki/palette.cpp
    src/doki/css.cpp
    src/doki/installer.cpp
    src/doki/apply.cpp
    src/doki/ui.cpp
    src/doki/config.cpp
    src/doki/selftest.cpp
    src/doki/overlay.cpp
    src/doki/ctext.cpp
    src/doki/assets.cpp
)

# Locate Qt6 for the plugin target.
# Priority for Qt6_DIR (pointing at lib/cmake/Qt6):
#   1. Cached Qt6_DIR (set via -DQt6_DIR=... on the command line).
#   2. DOKI_QT_DIR environment variable -> $DOKI_QT_DIR/lib/cmake/Qt6
#      (use this to point at a local Qt, e.g. E:/dev/qt-yusa/x64win).
#   3. CMAKE_PREFIX_PATH inherited from -DCMAKE_PREFIX_PATH=... (CI uses this).
# We intentionally do not hardcode any developer-specific Qt path here.
if(NOT DEFINED Qt6_DIR AND DEFINED ENV{DOKI_QT_DIR})
    set(Qt6_DIR "$ENV{DOKI_QT_DIR}/lib/cmake/Qt6" CACHE PATH "Qt6 CMake directory")
    message(STATUS "Using DOKI_QT_DIR for Qt6: $ENV{DOKI_QT_DIR}")
endif()

# Explicit early find_package so we can override imported target properties
# (IDA Qt import libs) before ida_add_plugin appends Qt6::* to the link list.
find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets)

# Override Qt6::{Core,Gui,Widgets} import libs with the IDA SDK's QT_NAMESPACE=QT
# Qt import libraries (idasdk/src/lib/x64_win_qt). Linking against a public Qt
# import lib would pull in non-namespaced Qt symbols and break IDA at runtime.
set(IDA_QT_LIB_DIR "" CACHE PATH "IDA SDK QT_NAMESPACE=QT Qt import library directory")
if(WIN32)
    if(NOT IDA_QT_LIB_DIR AND DEFINED ENV{IDA_QT_LIB_DIR})
        set(IDA_QT_LIB_DIR "$ENV{IDA_QT_LIB_DIR}")
    endif()
    if(NOT IDA_QT_LIB_DIR AND DEFINED ENV{IDASDK})
        if(EXISTS "$ENV{IDASDK}/src/lib/x64_win_qt")
            set(IDA_QT_LIB_DIR "$ENV{IDASDK}/src/lib/x64_win_qt")
        elseif(EXISTS "$ENV{IDASDK}/lib/x64_win_qt")
            set(IDA_QT_LIB_DIR "$ENV{IDASDK}/lib/x64_win_qt")
        endif()
    endif()

    if(IDA_QT_LIB_DIR)
        message(STATUS "Overriding Qt6 import libs with IDA SDK Qt libs from: ${IDA_QT_LIB_DIR}")
        foreach(module Core Gui Widgets)
            set(lib_path "${IDA_QT_LIB_DIR}/Qt6${module}.lib")
            if(NOT EXISTS "${lib_path}")
                message(FATAL_ERROR "Missing IDA Qt import lib: ${lib_path}")
            endif()
            set_property(TARGET Qt6::${module} PROPERTY IMPORTED_IMPLIB "${lib_path}")
            set_property(TARGET Qt6::${module} PROPERTY IMPORTED_IMPLIB_RELEASE "${lib_path}")
            set_property(TARGET Qt6::${module} PROPERTY IMPORTED_IMPLIB_RELWITHDEBINFO "${lib_path}")
            set_property(TARGET Qt6::${module} PROPERTY IMPORTED_IMPLIB_MINSIZEREL "${lib_path}")
            set_property(TARGET Qt6::${module} PROPERTY IMPORTED_IMPLIB_DEBUG "${lib_path}")
        endforeach()
    endif()
endif()

# ---------------------------------------------------------------------------
# libcurl (statically linked into the plugin).
#
# The runtime CDN fetch uses libcurl, loaded statically through CMake
# FetchContent. This decouples HTTPS downloads from the Qt Network stack
# and from the Qt SSL/OpenSSL runtime libraries.
#
# - DOKI_USE_EMBEDDED_CURL=ON (default): Fetch libcurl 8.7.1, build it
#     statically, link it into doki_theme.dll. The plugin no longer needs
#     a separate libcurl deployment.
# - DOKI_USE_EMBEDDED_CURL=OFF: Skip FetchContent. The runtime falls
#     back to dynamic libcurl loading via QLibrary, so the user can
#     still ship a libcurl runtime DLL if they prefer.
# ---------------------------------------------------------------------------
option(DOKI_USE_EMBEDDED_CURL "Statically link libcurl into the plugin" ON)
if(DOKI_USE_EMBEDDED_CURL)
    include(FetchContent)
    set(FETCHCONTENT_QUIET FALSE)

    set(DOKI_LIBCURL_VERSION "8.7.1")
    set(DOKI_LIBCURL_URL
        "https://github.com/curl/curl/releases/download/curl-${DOKI_LIBCURL_VERSION//./_}/curl-${DOKI_LIBCURL_VERSION}.tar.xz"
        "https://curl.se/download/curl-${DOKI_LIBCURL_VERSION}.tar.xz")

    FetchContent_Declare(
        doki_libcurl
        URL         ${DOKI_LIBCURL_URL}
        URL_HASH    SHA256=6fea2aac6a4610fbd0400afb0bcddbe7258a64c63f1f68e5855ebc0c659710cd
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE)

    # Configure the libcurl build before fetching so that the subproject
    # honors our static + Schannel settings without prompting.
    set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
    set(BUILD_STATIC_LIBS ON  CACHE BOOL "" FORCE)
    set(BUILD_CURL_EXE    OFF CACHE BOOL "" FORCE)
    set(BUILD_TESTING     OFF CACHE BOOL "" FORCE)
    set(BUILD_LIBCURL_DOCS OFF CACHE BOOL "" FORCE)
    set(ENABLE_CURL_MANUAL OFF CACHE BOOL "" FORCE)
    set(CURL_DISABLE_INSTALL ON CACHE BOOL "" FORCE)
    set(CURL_WERROR         OFF CACHE BOOL "" FORCE)
    set(PICKY_COMPILER      OFF CACHE BOOL "" FORCE)
    set(CURL_USE_LIBIDN2    OFF CACHE BOOL "" FORCE)
    set(CURL_USE_LIBPSL     OFF CACHE BOOL "" FORCE)
    set(CURL_USE_LIBSSH     OFF CACHE BOOL "" FORCE)
    set(CURL_USE_LIBSSH2    OFF CACHE BOOL "" FORCE)
    set(USE_LIBIDN2         OFF CACHE BOOL "" FORCE)
    set(USE_MANUAL          OFF CACHE BOOL "" FORCE)
    set(USE_NGHTTP2         OFF CACHE BOOL "" FORCE)
    set(CURL_BROTLI         OFF CACHE BOOL "" FORCE)
    set(CURL_ZSTD           OFF CACHE BOOL "" FORCE)
    set(CURL_DISABLE_LDAP   ON  CACHE BOOL "" FORCE)
    set(CURL_DISABLE_LDAPS  ON  CACHE BOOL "" FORCE)
    if(WIN32)
        set(CURL_USE_SCHANNEL    ON  CACHE BOOL "" FORCE)
        set(CURL_USE_OPENSSL     OFF CACHE BOOL "" FORCE)
        set(CURL_USE_MBEDTLS     OFF CACHE BOOL "" FORCE)
        set(CURL_USE_BEARSSL     OFF CACHE BOOL "" FORCE)
        set(CURL_USE_WOLFSSL     OFF CACHE BOOL "" FORCE)
    else()
        set(CURL_USE_OPENSSL     ON  CACHE BOOL "" FORCE)
    endif()

    FetchContent_MakeAvailable(doki_libcurl)

    # libcurl is a C project. On MSVC PIC is irrelevant, so disable it to
    # keep the static archive simple. On ELF/Mach-O the static libcurl is
    # linked into a shared plugin, so it must be position independent.
    if(WIN32)
        set_target_properties(libcurl_static PROPERTIES
                              POSITION_INDEPENDENT_CODE OFF)
    else()
        set_target_properties(libcurl_static PROPERTIES
                              POSITION_INDEPENDENT_CODE ON)
    endif()
endif()

ida_add_plugin(doki_theme
    TYPE QT
    QT_COMPONENTS Core Gui Widgets
    SOURCES
        ${DOKI_SOURCES}
    DEFINES
        QT_NAMESPACE=QT
        QT_CORE_LIB
        QT_DLL
        QT_GUI_LIB
        QT_THREAD_SUPPORT
        QT_WIDGETS_LIB
        DOKI_HAS_EMBEDDED_CURL=$<BOOL:${DOKI_USE_EMBEDDED_CURL}>
)

target_include_directories(doki_theme PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party
)

# Link libcurl (statically) when FetchContent is enabled. libcurl's static
# target uses PRIVATE link libraries for the system deps (ws2_32, bcrypt,
# crypt32 on Windows; pthread, dl, m on Linux), so we add them here too
# to ensure they end up on the link line of the plugin DLL.
if(DOKI_USE_EMBEDDED_CURL)
    target_link_libraries(doki_theme PRIVATE CURL::libcurl)
    if(WIN32)
        target_link_libraries(doki_theme PRIVATE ws2_32 bcrypt crypt32)
    else()
        target_link_libraries(doki_theme PRIVATE pthread dl m)
        if(APPLE)
            target_link_libraries(doki_theme PRIVATE
                "-framework Security"
                "-framework CoreFoundation"
                "-framework CoreServices"
                "-framework SystemConfiguration")
        endif()
    endif()
endif()
# ---------------------------------------------------------------------------
# Embed generated/theme_catalog.json directly into the plugin DLL.
#
# On by default so end users get a single-file install (the catalog ships
# inside doki_theme.dll, no theme_catalog.json needs to be deployed to
# $IDAUSR/doki-theme/). Pass -DDOKI_EMBED_CATALOG=OFF to fall back to the
# on-disk path during local iteration on the catalog generator.
#
# DOKI_HAS_EMBEDDED_CATALOG is consumed as a preprocessor #if by plugin.cpp,
# so it must be a literal 0/1 (not a generator expression) at TU eval time.
# Defined here (before target_compile_definitions below) so its value is
# already known when the target properties are recorded.
# ---------------------------------------------------------------------------
option(DOKI_EMBED_CATALOG "Embed generated/theme_catalog.json into the plugin DLL" ON)

set(DOKI_HAS_EMBEDDED_CATALOG 0)
if(DOKI_EMBED_CATALOG)
    set(_doki_catalog_json "${CMAKE_CURRENT_SOURCE_DIR}/generated/theme_catalog.json")
    set(_doki_catalog_hpp  "${CMAKE_CURRENT_BINARY_DIR}/theme_catalog_embed.hpp")

    if(NOT EXISTS "${_doki_catalog_json}")
        message(FATAL_ERROR
            "DOKI_EMBED_CATALOG=ON but '${_doki_catalog_json}' is missing. "
            "Run tools\\generate_theme_catalog.ps1 (or pass -DDOKI_EMBED_CATALOG=OFF).")
    endif()

    add_custom_command(
        OUTPUT  "${_doki_catalog_hpp}"
        COMMAND ${CMAKE_COMMAND}
                -D INPUT_FILE="${_doki_catalog_json}"
                -D OUTPUT_FILE="${_doki_catalog_hpp}"
                -D VAR_NAME=theme_catalog_json
                -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed_file.cmake"
        DEPENDS "${_doki_catalog_json}"
                "${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed_file.cmake"
        COMMENT "Embedding theme_catalog.json into theme_catalog_embed.hpp"
        VERBATIM)

    add_custom_target(generate_embedded_catalog
        DEPENDS "${_doki_catalog_hpp}")
    add_dependencies(doki_theme generate_embedded_catalog)

    target_sources(doki_theme PRIVATE "${_doki_catalog_hpp}")
    target_include_directories(doki_theme PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
    set(DOKI_HAS_EMBEDDED_CATALOG 1)
endif()

target_compile_definitions(doki_theme PRIVATE
    DOKI_VERSION="${DOKI_VERSION}"
    DOKI_HAS_EMBEDDED_CATALOG=${DOKI_HAS_EMBEDDED_CATALOG}
)

# nlohmann/json plus the embedded catalog generate a lot of template/initializer
# code; /bigobj keeps MSVC from exhausting the default object-file section limit.
if(MSVC)
    target_compile_options(doki_theme PRIVATE /bigobj /utf-8)
endif()

# Regenerate the theme catalog from the snapshotted upstream
# definitions. This is a manual step by design: it requires network
# access (for the initial fetch_upstream.ps1) and is not run on every
# `cmake --build`. Run `tools\fetch_upstream.ps1` first to update the
# pinned snapshot, then `tools\generate_theme_catalog.ps1` (or the
# `generate_catalog` target below) to refresh generated/theme_catalog.json.
if(WIN32)
    add_custom_target(generate_catalog
        COMMAND powershell -ExecutionPolicy Bypass
                -File "${CMAKE_CURRENT_SOURCE_DIR}/tools/generate_theme_catalog.ps1"
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
        COMMENT "Generating theme_catalog.json from upstream definitions")

    add_custom_target(fetch_upstream
        COMMAND powershell -ExecutionPolicy Bypass
                -File "${CMAKE_CURRENT_SOURCE_DIR}/tools/fetch_upstream.ps1"
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
        COMMENT "Snapshotting doki-master-theme definitions into third_party/")

    # Packaging: stage the DLL, manifest, logo and docs into a plugin
    # archive. The theme catalog is embedded into doki_theme.dll by the
    # embed step above (DOKI_EMBED_CATALOG=ON), so no separate catalog
    # file needs to be staged.
    #
    # One archive per release: the plugin is built against the oldest
    # supported IDA SDK and stays valid for every IDA version in the
    # range that ida-plugin.json declares, so the archive is not tied
    # to a single IDA version.
    #
    # ida-cmake reports IDA_SDK_VERSION as "<major>.<minor * 100>",
    # e.g. "9.30" for SDK 930. IDA itself reports "9.3", and that is the
    # form the version specifier uses, so drop the trailing zero.
    set(DOKI_IDA_VERSION "${IDA_SDK_VERSION}")
    if(DOKI_IDA_VERSION MATCHES "^([0-9]+)\\.([0-9]+)0$")
        set(DOKI_IDA_VERSION "${CMAKE_MATCH_1}.${CMAKE_MATCH_2}")
    endif()

    add_custom_target(package
        COMMAND powershell -ExecutionPolicy Bypass
                -File "${CMAKE_CURRENT_SOURCE_DIR}/tools/package.ps1"
                "-Version" "${DOKI_VERSION}"
                "-IdaVersion" "${DOKI_IDA_VERSION}"
        DEPENDS doki_theme
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
        COMMENT "Packaging doki-theme v${DOKI_VERSION} (built against IDA ${DOKI_IDA_VERSION})")
endif()
