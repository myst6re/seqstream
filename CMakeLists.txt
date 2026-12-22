# seqstream
# Copyright (C) 2026 seqstream contributors
#
# This program is free software: you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation, either version 3 of the License, or
# (at your option) any later version.
#
# This program is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
# GNU General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with this program.  If not, see <https://www.gnu.org/licenses/>.
#
# SPDX-License-Identifier: GPL-3.0-or-later

cmake_minimum_required(VERSION 3.16)

option(USE_STATIC_MSVC_RUNTIME "Use static MSVC runtime (/MT)" OFF)

if(USE_STATIC_MSVC_RUNTIME AND NOT DEFINED CMAKE_MSVC_RUNTIME_LIBRARY)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()


project(seqstream VERSION 0.1 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

option(SEQSTREAM_TOOLS "Build the command line tools" ON)
option(SEQSTREAM_INSTALL "Install the library, its header and its CMake package" ON)

# FluidSynth: its CMake package (2.4+), else pkg-config
find_package(FluidSynth CONFIG QUIET)
if(TARGET FluidSynth::libfluidsynth)
    set(SEQSTREAM_FLUIDSYNTH FluidSynth::libfluidsynth)
    set(SEQSTREAM_FLUIDSYNTH_PACKAGE ON)
else()
    set(SEQSTREAM_FLUIDSYNTH_PACKAGE OFF)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(FLUIDSYNTH REQUIRED IMPORTED_TARGET fluidsynth>=2.1)
    set(SEQSTREAM_FLUIDSYNTH PkgConfig::FLUIDSYNTH)
endif()

add_library(seqstream
    src/dls.cpp
    src/midi.cpp
    src/riff.cpp
    src/segment.cpp
    src/segment_player.cpp
    src/library_stream.cpp
    src/reverb.cpp
    src/seqstream.cpp
    src/sf2.cpp
    src/synth.cpp
)
target_include_directories(seqstream
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
    PRIVATE
        src
)
target_link_libraries(seqstream PRIVATE ${SEQSTREAM_FLUIDSYNTH})

find_package(openpsf CONFIG REQUIRED)
target_link_libraries(seqstream PRIVATE openpsf::openpsf)

if(MSVC)
    target_compile_definitions(seqstream PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()

if(SEQSTREAM_TOOLS)
    add_executable(seqstream_render tools/seqstream_render.cpp)
    target_link_libraries(seqstream_render PRIVATE seqstream)
endif()

if(SEQSTREAM_INSTALL)
    include(GNUInstallDirs)
    include(CMakePackageConfigHelpers)

    install(TARGETS seqstream
        EXPORT seqstreamTargets
        ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
        LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    )
    install(FILES include/seqstream.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
    install(EXPORT seqstreamTargets
        NAMESPACE seqstream::
        DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/seqstream
    )

    # The static library: its dependencies are found again by the programs linking it
    if(BUILD_SHARED_LIBS)
        set(SEQSTREAM_NEEDS_DEPENDENCIES OFF)
    else()
        set(SEQSTREAM_NEEDS_DEPENDENCIES ON)
    endif()
    configure_package_config_file(cmake/seqstreamConfig.cmake.in
        "${CMAKE_CURRENT_BINARY_DIR}/seqstreamConfig.cmake"
        INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/seqstream
    )
    write_basic_package_version_file("${CMAKE_CURRENT_BINARY_DIR}/seqstreamConfigVersion.cmake"
        COMPATIBILITY SameMinorVersion
    )
    install(FILES
        "${CMAKE_CURRENT_BINARY_DIR}/seqstreamConfig.cmake"
        "${CMAKE_CURRENT_BINARY_DIR}/seqstreamConfigVersion.cmake"
        DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/seqstream
    )
endif()
