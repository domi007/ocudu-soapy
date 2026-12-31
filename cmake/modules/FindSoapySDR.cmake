# SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
# SPDX-License-Identifier: BSD-3-Clause-Open-MPI

# Finds the SoapySDR library. Defines:
#  SoapySDR_FOUND        - the library and its headers are available
#  SoapySDR_INCLUDE_DIRS - header directory
#  SoapySDR_LIBRARIES    - library to link
#  SoapySDR_VERSION      - library API version

find_path(SoapySDR_INCLUDE_DIRS NAMES SoapySDR/Device.hpp
        HINTS "$ENV{SoapySDR_DIR}/include")
find_library(SoapySDR_LIBRARIES NAMES SoapySDR
        HINTS "$ENV{SoapySDR_DIR}/lib")

# The API version is encoded in SoapySDR/Version.h as 0xAAIIPPPP: major, minor and patch.
set(SoapySDR_VERSION "")
if (EXISTS "${SoapySDR_INCLUDE_DIRS}/SoapySDR/Version.h")
    file(STRINGS "${SoapySDR_INCLUDE_DIRS}/SoapySDR/Version.h" _soapy_version_line
            REGEX "^#define SOAPY_SDR_API_VERSION 0x[0-9a-fA-F]+")
    if (_soapy_version_line MATCHES "0x([0-9a-fA-F][0-9a-fA-F])([0-9a-fA-F][0-9a-fA-F])([0-9a-fA-F]+)")
        math(EXPR _soapy_major "0x${CMAKE_MATCH_1}")
        math(EXPR _soapy_minor "0x${CMAKE_MATCH_2}")
        math(EXPR _soapy_patch "0x${CMAKE_MATCH_3}")
        set(SoapySDR_VERSION "${_soapy_major}.${_soapy_minor}.${_soapy_patch}")
    endif ()
    unset(_soapy_version_line)
endif ()

include(FindPackageHandleStandardArgs)
find_package_handle_standard_args(SoapySDR
        REQUIRED_VARS SoapySDR_LIBRARIES SoapySDR_INCLUDE_DIRS
        VERSION_VAR SoapySDR_VERSION)
mark_as_advanced(SoapySDR_LIBRARIES SoapySDR_INCLUDE_DIRS)
