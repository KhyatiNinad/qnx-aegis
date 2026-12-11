# QNX-Aegis (qnx-aegis)
# QNX is a descriptor only. Not affiliated with BlackBerry/QNX.
cmake_minimum_required(VERSION 3.20)
project(qnx_aegis VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(AEGIS_BUILD_TESTS "Build QNX-Aegis unit and integration tests" ON)
option(AEGIS_WITH_LADECIDE "Link libladecide from deps/qnx-decision-inference if present" OFF)
option(AEGIS_WITH_VLM_PIPELINE "Link vlm_pipeline from deps/qnx-vlm-pipeline if present" OFF)
option(AEGIS_WITH_AGENT_RUNTIME "Link actuard/agent_runtime from deps/qnx-agent-runtime if present" OFF)
option(AEGIS_FETCH_DEPS "Fetch sibling QNX repos via FetchContent when deps/ is empty" OFF)

# Pure C11 deterministic safety core (shared by live Tier 0 and Counterfactual Replay)
add_library(aegis_core STATIC
    common/src/sha256.c
    common/src/jsmn_validator.c
    common/src/aegis_core.c
)

target_include_directories(aegis_core
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/common/include>
        $<INSTALL_INTERFACE:include>
)

if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang|QCC")
    target_compile_options(aegis_core PRIVATE -Wall -Wextra -Werror -Wpedantic)
endif()

if(UNIX AND NOT QNX)
    target_link_libraries(aegis_core PUBLIC m)
elseif(QNX)
    target_link_libraries(aegis_core PUBLIC m)
endif()

# Optional sibling submodule wiring (Phase 2/3)
if(AEGIS_WITH_LADECIDE AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/deps/qnx-decision-inference/CMakeLists.txt")
    add_subdirectory(deps/qnx-decision-inference EXCLUDE_FROM_ALL)
endif()

if(AEGIS_WITH_VLM_PIPELINE AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/deps/qnx-vlm-pipeline/CMakeLists.txt")
    add_subdirectory(deps/qnx-vlm-pipeline EXCLUDE_FROM_ALL)
endif()

if(AEGIS_WITH_AGENT_RUNTIME AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/deps/qnx-agent-runtime/CMakeLists.txt")
    add_subdirectory(deps/qnx-agent-runtime EXCLUDE_FROM_ALL)
endif()

if(AEGIS_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests/unit)
endif()
