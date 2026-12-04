cmake_minimum_required(VERSION 3.16)
# Version shown in hello / Diagnostics: release tags (v*) only, so deploy/<rev> tags never appear.
execute_process(COMMAND git describe --tags --match "v*" --always --dirty
  WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
  OUTPUT_VARIABLE PROJECT_VER OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(cw_trainer)
