#!/usr/bin/env -S cmake -P

# SPDX-FileCopyrightText: Copyright 2026 crueter
# SPDX-License-Identifier: LGPL-3.0-or-later

cmake_minimum_required(VERSION 3.31)

include(${CMAKE_CURRENT_LIST_DIR}/ScriptUtils.cmake)

set(pwd ${CMAKE_SOURCE_DIR})

set(host "https://git.crueter.xyz")
set(repo "CMake/CPMUtil")
set(release "releases/download/continuous")
set(filename CPMUtil.tar.zst)

mktempdir(TMP)

set(url "${host}/${repo}/${release}/${filename}")
set(file ${TMP}/${filename})

cpm_download(${url} ${file})

file(ARCHIVE_EXTRACT
    INPUT ${file}
    DESTINATION ${pwd})

echo("Updated CPMUtil")
file(REMOVE_RECURSE ${TMP})
