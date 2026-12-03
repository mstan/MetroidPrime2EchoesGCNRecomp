# SPDX-License-Identifier: MIT
cmake_minimum_required(VERSION 3.25)
project(GameCubeTitle LANGUAGES C CXX)
set(GCNLLR_ENGINE_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/gcnllr" CACHE PATH "Pinned GameCube engine")
include("${GCNLLR_ENGINE_SOURCE_DIR}/cmake/Title.cmake")
gcnllr_add_title("${CMAKE_CURRENT_SOURCE_DIR}")
