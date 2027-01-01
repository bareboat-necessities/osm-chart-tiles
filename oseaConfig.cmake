# Copyright (c) 2026 Mikhail Grushinskiy
include(CMakeFindDependencyMacro)
find_dependency(nlohmann_json 3.10)
find_dependency(PkgConfig)
pkg_check_modules(ZSTD REQUIRED IMPORTED_TARGET libzstd>=1.5)
include("${CMAKE_CURRENT_LIST_DIR}/oseaTargets.cmake")
