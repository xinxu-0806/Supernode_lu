cmake_minimum_required(VERSION 3.18)
project(supernode_lu_stats LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_C_STANDARD 99)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()
find_package(OpenMP REQUIRED COMPONENTS C CXX)
set(HISLU_TP ${CMAKE_SOURCE_DIR}/third_party/hislu)
set(METIS_TP ${CMAKE_SOURCE_DIR}/third_party/metis)
set(GEN ${CMAKE_BINARY_DIR}/generated)
file(MAKE_DIRECTORY ${GEN}/include ${GEN}/hislu/src/ordering)

# ---- SuiteSparse (AMD, BTF, config): use an existing install; require >= 5.10.1 ----
set(SUITESPARSE_ROOT "${CMAKE_SOURCE_DIR}/third_party/suitesparse"
    CACHE PATH "Prefix with include/suitesparse and lib/x86_64-linux-gnu (SuiteSparse >= 5.10.1); default: the copy in third_party/suitesparse")
find_path(SS_INCLUDE SuiteSparse_config.h HINTS ${SUITESPARSE_ROOT}/include/suitesparse ${SUITESPARSE_ROOT}/include REQUIRED)
find_library(SS_AMD NAMES libamd.a amd HINTS ${SUITESPARSE_ROOT}/lib/x86_64-linux-gnu ${SUITESPARSE_ROOT}/lib REQUIRED)
find_library(SS_BTF NAMES libbtf.a btf HINTS ${SUITESPARSE_ROOT}/lib/x86_64-linux-gnu ${SUITESPARSE_ROOT}/lib REQUIRED)
find_library(SS_CONFIG NAMES libsuitesparseconfig.a suitesparseconfig HINTS ${SUITESPARSE_ROOT}/lib/x86_64-linux-gnu ${SUITESPARSE_ROOT}/lib REQUIRED)
file(STRINGS ${SS_INCLUDE}/SuiteSparse_config.h _ss_ver REGEX "^#define SUITESPARSE_(MAIN|SUB|SUBSUB)_VERSION")
string(REGEX REPLACE ".*SUITESPARSE_MAIN_VERSION ([0-9]+).*" "\\1" _ss_major "${_ss_ver}")
string(REGEX REPLACE ".*SUITESPARSE_SUB_VERSION ([0-9]+).*" "\\1" _ss_minor "${_ss_ver}")
if(NOT _ss_major OR "${_ss_major}.${_ss_minor}" VERSION_LESS "5.10")
  message(FATAL_ERROR "SuiteSparse >= 5.10.1 required, found ${_ss_major}.${_ss_minor} in ${SS_INCLUDE}")
endif()
message(STATUS "SuiteSparse ${_ss_major}.${_ss_minor} from ${SS_INCLUDE}")

# ---- METIS 5.1.0 + GKlib with 32-bit idx_t/real_t (HiSLU: parallel_module.cpp:14 static_assert(sizeof(idx_t)==sizeof(int))) ----
# The copy in third_party/metis is untouched; a patched metis.h is generated here and found first.
file(READ ${METIS_TP}/include/metis.h _metis_h)
string(REGEX REPLACE "#define IDXTYPEWIDTH[ \t]+64" "#define IDXTYPEWIDTH 32" _metis_h "${_metis_h}")
string(REGEX REPLACE "#define REALTYPEWIDTH[ \t]+64" "#define REALTYPEWIDTH 32" _metis_h "${_metis_h}")
if(NOT _metis_h MATCHES "#define IDXTYPEWIDTH 32" OR NOT _metis_h MATCHES "#define REALTYPEWIDTH 32")
  message(FATAL_ERROR "could not patch metis.h to 32-bit idx/real")
endif()
file(WRITE ${GEN}/include/metis.h "${_metis_h}")
file(GLOB GKLIB_SRC ${METIS_TP}/GKlib/*.c)
file(GLOB METIS_SRC ${METIS_TP}/libmetis/*.c)
add_library(metis32 STATIC ${GKLIB_SRC} ${METIS_SRC})
target_include_directories(metis32 PUBLIC ${GEN}/include)
target_include_directories(metis32 PRIVATE ${METIS_TP}/GKlib ${METIS_TP}/libmetis)
target_compile_definitions(metis32 PRIVATE LINUX _FILE_OFFSET_BITS=64 NDEBUG NDEBUG2)
target_compile_options(metis32 PRIVATE -fPIC -fno-strict-aliasing -w)
target_link_libraries(metis32 PUBLIC m OpenMP::OpenMP_C)

# ---- HiSLU CPU chain: verbatim copy + our patch on nested_dissection.cpp (applied to a generated copy) ----
find_program(PATCH_EXE patch REQUIRED)
set(ND_GEN ${GEN}/hislu/src/ordering/nested_dissection.cpp)
add_custom_command(OUTPUT ${ND_GEN}
  COMMAND ${CMAKE_COMMAND} -E copy ${HISLU_TP}/src/ordering/nested_dissection.cpp ${ND_GEN}
  COMMAND ${PATCH_EXE} -p3 ${ND_GEN} ${CMAKE_SOURCE_DIR}/patches/hislu/nested_dissection_force_amd.patch
  COMMAND ${PATCH_EXE} -p3 ${ND_GEN} ${CMAKE_SOURCE_DIR}/patches/hislu/nested_dissection_no_btf.patch
  COMMAND ${PATCH_EXE} -p3 ${ND_GEN} ${CMAKE_SOURCE_DIR}/patches/hislu/nested_dissection_dense_last.patch
  DEPENDS ${HISLU_TP}/src/ordering/nested_dissection.cpp ${CMAKE_SOURCE_DIR}/patches/hislu/nested_dissection_force_amd.patch
          ${CMAKE_SOURCE_DIR}/patches/hislu/nested_dissection_no_btf.patch
          ${CMAKE_SOURCE_DIR}/patches/hislu/nested_dissection_dense_last.patch
  COMMENT "Patching nested_dissection.cpp (SNLU_FORCE_AMD, SNLU_NO_BTF, SNLU_DENSE_LAST switches)")
set(HISLU_SRC
  ${HISLU_TP}/src/io/matrix_reader.cpp ${HISLU_TP}/src/io/serial_reader.cpp
  ${HISLU_TP}/src/preprocessing/matching.cpp ${HISLU_TP}/src/preprocessing/preprocessing.cpp
  ${ND_GEN}
  ${HISLU_TP}/src/ordering/worker_pool.cpp ${HISLU_TP}/src/ordering/parallel_module.cpp
  ${HISLU_TP}/src/analysis/symbolic.cpp ${HISLU_TP}/src/analysis/supernode/structure.cpp
  ${HISLU_TP}/src/analysis/supernode/plan.cpp)
add_library(hislu_cpu STATIC ${HISLU_SRC})
target_include_directories(hislu_cpu PUBLIC ${HISLU_TP}/include)
target_include_directories(hislu_cpu PRIVATE ${SS_INCLUDE})
target_compile_definitions(hislu_cpu PUBLIC HISLU_DEBUG=0)
target_link_libraries(hislu_cpu PUBLIC metis32 ${SS_BTF} ${SS_AMD} ${SS_CONFIG} OpenMP::OpenMP_CXX ${CMAKE_DL_LIBS})

# ---- our tools ----
add_library(fpga_stats STATIC tools/stats/fpga_plan_stats.cpp tools/stats/mm_reader.cpp tools/stats/row_compressed_stats.cpp tools/stats/spec_check.cpp)
target_include_directories(fpga_stats PUBLIC tools/stats)
target_link_libraries(fpga_stats PUBLIC hislu_cpu)
add_executable(plan_stats tools/stats/plan_stats.cpp)
target_link_libraries(plan_stats PRIVATE fpga_stats)
add_executable(test_stats tools/stats/test_stats.cpp)
target_link_libraries(test_stats PRIVATE fpga_stats)
add_executable(suitesparse_smoke tests/suitesparse_smoke.cpp)
target_include_directories(suitesparse_smoke PRIVATE ${SS_INCLUDE})
target_link_libraries(suitesparse_smoke PRIVATE ${SS_BTF} ${SS_AMD} ${SS_CONFIG})
add_executable(mm_info tools/stats/mm_info.cpp)
target_link_libraries(mm_info PRIVATE fpga_stats)
add_executable(btf_info tools/stats/btf_info.cpp)
target_include_directories(btf_info PRIVATE ${SS_INCLUDE})
target_link_libraries(btf_info PRIVATE fpga_stats)
add_executable(test_row_compressed tools/stats/test_row_compressed.cpp)
target_link_libraries(test_row_compressed PRIVATE fpga_stats)
add_executable(degree_info tools/stats/degree_info.cpp)
target_link_libraries(degree_info PRIVATE fpga_stats)
add_executable(test_spec_check tools/stats/test_spec_check.cpp)
target_link_libraries(test_spec_check PRIVATE fpga_stats)

# ---- M-1 step 2: planner ----
add_library(planner_core STATIC tools/planner/planner.cpp tools/planner/static_check.cpp)
target_include_directories(planner_core PUBLIC tools/planner)
target_link_libraries(planner_core PUBLIC hislu_cpu)
add_executable(test_planner tools/planner/test_planner.cpp)
target_link_libraries(test_planner PRIVATE planner_core)
add_library(planner_pre STATIC tools/planner/preprocess.cpp)
target_include_directories(planner_pre PUBLIC tools/planner tools/stats)
target_link_libraries(planner_pre PUBLIC planner_core fpga_stats)
add_executable(snlu_plan tools/planner/snlu_plan.cpp)
target_link_libraries(snlu_plan PRIVATE planner_pre)
add_executable(snlu_check tools/planner/snlu_check.cpp)   # static check of the streams of a plan directory (M0 hand-built tests)
target_link_libraries(snlu_check PRIVATE planner_core)
add_executable(mk_example_plans tools/planner/mk_example_plans.cpp)   # plan directories of the hand-derived M0 examples (hw/m0/regress.sh)
target_link_libraries(mk_example_plans PRIVATE planner_core)

# ---- M-1 step 3: golden ----
add_library(golden_core STATIC tools/golden/golden.cpp)
target_include_directories(golden_core PUBLIC tools/golden tools/planner)
target_compile_options(golden_core PRIVATE -O2 -ffp-contract=off -mno-fma -mavx512f -mavx512dq)
add_executable(test_golden tools/golden/test_golden.cpp)
target_compile_options(test_golden PRIVATE -O1 -ffp-contract=off -mno-fma -mavx512f -mavx512dq)
target_link_libraries(test_golden PRIVATE golden_core planner_core)
add_library(golden_check STATIC tools/golden/check.cpp)
target_include_directories(golden_check PUBLIC tools/golden)
target_link_libraries(golden_check PUBLIC fpga_stats)
add_executable(snlu_golden tools/golden/snlu_golden.cpp)
target_compile_options(snlu_golden PRIVATE -O2 -ffp-contract=off -mno-fma)
target_link_libraries(snlu_golden PRIVATE golden_core golden_check)
add_executable(snlu_cmp tools/golden/snlu_cmp.cpp)
target_link_libraries(snlu_cmp PRIVATE golden_check)

# ---- M-1 step 4: cycle model ----
add_library(cyclemodel_core STATIC tools/cyclemodel/cyclemodel.cpp)
target_include_directories(cyclemodel_core PUBLIC tools/cyclemodel tools/planner)
add_executable(snlu_cycles tools/cyclemodel/snlu_cycles.cpp)
target_link_libraries(snlu_cycles PRIVATE cyclemodel_core)
add_executable(test_cyclemodel tools/cyclemodel/test_cyclemodel.cpp)
target_link_libraries(test_cyclemodel PRIVATE cyclemodel_core planner_core)
add_executable(snlu_explore tools/planner/snlu_explore.cpp)
target_link_libraries(snlu_explore PRIVATE planner_pre cyclemodel_core)
add_executable(snlu_mc tools/planner/snlu_mc.cpp)
target_link_libraries(snlu_mc PRIVATE planner_pre cyclemodel_core)
