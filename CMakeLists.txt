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

include(FetchContent)
include(GNUInstallDirs)
include(CMakePackageConfigHelpers)
find_package(Threads REQUIRED)

option(AEGIS_BUILD_TESTS "Build QNX-Aegis unit and integration tests" ON)
option(AEGIS_WITH_LADECIDE "Link libladecide from qnx-decision-inference" ON)
option(AEGIS_WITH_VLM_PIPELINE "Link vlm_core from qnx-vlm-pipeline" ON)
option(AEGIS_WITH_AGENT_RUNTIME "Link qnx-agent-runtime (agentd/agent-gwd/actuard)" ON)
option(AEGIS_FETCH_DEPS "Fetch missing dependencies from GitHub via FetchContent when deps/ is absent" ON)

set(AEGIS_LADECIDE_GIT_REPOSITORY "https://github.com/KhyatiNinad/qnx-decision-inference.git" CACHE STRING "Git URL for qnx-decision-inference")
set(AEGIS_LADECIDE_GIT_TAG "4ce3870515081e8010efa5ddae942fa58d7a17be" CACHE STRING "Pinned commit SHA for qnx-decision-inference")
set(AEGIS_VLM_GIT_REPOSITORY "https://github.com/KhyatiNinad/qnx-vlm-pipeline.git" CACHE STRING "Git URL for qnx-vlm-pipeline")
set(AEGIS_VLM_GIT_TAG "3984b73d20d8c614742fd85e61da304c0b1780da" CACHE STRING "Pinned commit SHA for qnx-vlm-pipeline")
set(AEGIS_AGENT_RUNTIME_GIT_REPOSITORY "https://github.com/KhyatiNinad/qnx-agent-runtime.git" CACHE STRING "Git URL for qnx-agent-runtime")
set(AEGIS_AGENT_RUNTIME_GIT_TAG "83811cb88a07224301e30f43dbc8966f46add92a" CACHE STRING "Pinned commit SHA for qnx-agent-runtime")

# Pure C11 deterministic safety core (shared by live Tier 0 and Counterfactual Replay)
add_library(aegis_core STATIC
    common/src/sha256.c
    common/src/jsmn_validator.c
    common/src/aegis_core.c
)
add_library(qnx_aegis::aegis_core ALIAS aegis_core)

target_include_directories(aegis_core
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/common/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)

if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang|QCC")
    target_compile_options(aegis_core PRIVATE -Wall -Wextra -Werror -Wpedantic)
endif()

target_link_libraries(aegis_core PUBLIC m)

# 1. Resolve qnx-decision-inference (deps/ submodule or GitHub FetchContent)
set(_HAS_LADECIDE OFF)
if(AEGIS_WITH_LADECIDE)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/deps/qnx-decision-inference/libladecide/CMakeLists.txt")
        set(_LADECIDE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/deps/qnx-decision-inference/libladecide")
    elseif(AEGIS_FETCH_DEPS)
        FetchContent_Declare(
            qnx_decision_inference_ext
            GIT_REPOSITORY "${AEGIS_LADECIDE_GIT_REPOSITORY}"
            GIT_TAG "${AEGIS_LADECIDE_GIT_TAG}"
        )
        FetchContent_Populate(qnx_decision_inference_ext)
        if(EXISTS "${qnx_decision_inference_ext_SOURCE_DIR}/libladecide/CMakeLists.txt")
            set(_LADECIDE_ROOT "${qnx_decision_inference_ext_SOURCE_DIR}/libladecide")
        endif()
    endif()
    if(DEFINED _LADECIDE_ROOT)
        add_subdirectory("${_LADECIDE_ROOT}" qnx_ladecide_build EXCLUDE_FROM_ALL)
        set(_HAS_LADECIDE ON)
    endif()
endif()

# 2. Resolve qnx-vlm-pipeline (deps/ submodule or GitHub FetchContent)
set(_HAS_VLM_PIPELINE OFF)
if(AEGIS_WITH_VLM_PIPELINE)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/deps/qnx-vlm-pipeline/CMakeLists.txt")
        set(_VLM_DIR "${CMAKE_CURRENT_SOURCE_DIR}/deps/qnx-vlm-pipeline")
    elseif(AEGIS_FETCH_DEPS)
        FetchContent_Declare(
            qnx_vlm_pipeline_ext
            GIT_REPOSITORY "${AEGIS_VLM_GIT_REPOSITORY}"
            GIT_TAG "${AEGIS_VLM_GIT_TAG}"
        )
        FetchContent_Populate(qnx_vlm_pipeline_ext)
        if(EXISTS "${qnx_vlm_pipeline_ext_SOURCE_DIR}/CMakeLists.txt")
            set(_VLM_DIR "${qnx_vlm_pipeline_ext_SOURCE_DIR}")
        endif()
    endif()
    if(DEFINED _VLM_DIR)
        set(QNX_VLM_BUILD_TESTS OFF CACHE BOOL "" FORCE)
        add_subdirectory("${_VLM_DIR}" qnx_vlm_build EXCLUDE_FROM_ALL)
        set(_HAS_VLM_PIPELINE ON)
    endif()
endif()

# 3. Resolve qnx-agent-runtime (deps/ submodule or GitHub FetchContent)
set(_HAS_AGENT_RUNTIME OFF)
if(AEGIS_WITH_AGENT_RUNTIME)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/deps/qnx-agent-runtime/CMakeLists.txt")
        set(_AR_DIR "${CMAKE_CURRENT_SOURCE_DIR}/deps/qnx-agent-runtime")
    elseif(AEGIS_FETCH_DEPS)
        FetchContent_Declare(
            qnx_agent_runtime_ext
            GIT_REPOSITORY "${AEGIS_AGENT_RUNTIME_GIT_REPOSITORY}"
            GIT_TAG "${AEGIS_AGENT_RUNTIME_GIT_TAG}"
        )
        FetchContent_Populate(qnx_agent_runtime_ext)
        if(EXISTS "${qnx_agent_runtime_ext_SOURCE_DIR}/CMakeLists.txt")
            set(_AR_DIR "${qnx_agent_runtime_ext_SOURCE_DIR}")
        endif()
    endif()
    if(DEFINED _AR_DIR)
        add_subdirectory("${_AR_DIR}" qnx_agent_runtime_build EXCLUDE_FROM_ALL)
        set(_HAS_AGENT_RUNTIME ON)
    endif()
endif()

# Phase 2: Native QNX 8.0 Resource Managers
if(CMAKE_SYSTEM_NAME STREQUAL "QNX")
    add_executable(aegis_gate qnx_runtime/aegis_gate/aegis_gate.c)
    target_link_libraries(aegis_gate PRIVATE aegis_core slog2)
    target_compile_options(aegis_gate PRIVATE -Wall -Wextra -Werror -Wpedantic)

    add_executable(aegis_recorderd qnx_runtime/aegis_recorderd/aegis_recorderd.c)
    target_link_libraries(aegis_recorderd PRIVATE aegis_core slog2 socket)
    target_compile_options(aegis_recorderd PRIVATE -Wall -Wextra -Werror -Wpedantic)

    add_executable(sim_plant qnx_runtime/sim_plant/sim_plant.c)
    target_link_libraries(sim_plant PRIVATE aegis_core slog2 socket)
    target_compile_options(sim_plant PRIVATE -Wall -Wextra -Werror -Wpedantic)
endif()

# Phase 3: Tier 1 (sys1_reflex), Tier 2 (vlm_advisor), and YAML Supervisor (aegis_agent)
if(_HAS_LADECIDE)
    add_executable(sys1_reflex qnx_runtime/sys1_reflex/sys1_reflex.cpp)
    target_link_libraries(sys1_reflex PRIVATE aegis_core ladecide Threads::Threads)
    if(CMAKE_SYSTEM_NAME STREQUAL "QNX")
        target_link_libraries(sys1_reflex PRIVATE slog2)
    endif()
endif()

if(_HAS_VLM_PIPELINE)
    add_executable(vlm_advisor qnx_runtime/vlm_advisor/vlm_advisor.cpp)
    target_link_libraries(vlm_advisor PRIVATE aegis_core vlm_core Threads::Threads)
    target_include_directories(vlm_advisor PRIVATE "${_VLM_DIR}/vlm_server")
    if(CMAKE_SYSTEM_NAME STREQUAL "QNX")
        target_link_libraries(vlm_advisor PRIVATE slog2 socket)
    endif()
endif()

if(_HAS_AGENT_RUNTIME)
    add_executable(aegis_agent qnx_runtime/aegis_agent/aegis_agent.cpp)
    target_link_libraries(aegis_agent PRIVATE aegis_core agentd_lib agent_gwd_lib actuard_lib Threads::Threads)
    target_include_directories(aegis_agent PRIVATE
        "${_AR_DIR}/agentd"
        "${_AR_DIR}/agent-gwd"
        "${_AR_DIR}/actuard"
    )
    if(CMAKE_SYSTEM_NAME STREQUAL "QNX")
        target_link_libraries(aegis_agent PRIVATE slog2 socket)
    endif()
endif()

# Install & Export aegis_core as find_package(qnx_aegis) -> qnx_aegis::aegis_core
install(TARGETS aegis_core EXPORT qnx_aegisTargets
    ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
    LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
)
install(DIRECTORY common/include/ DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}")
install(EXPORT qnx_aegisTargets
    FILE qnx_aegisTargets.cmake
    NAMESPACE qnx_aegis::
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/qnx_aegis"
)
configure_package_config_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/qnx_aegisConfig.cmake.in"
    "${CMAKE_CURRENT_BINARY_DIR}/qnx_aegisConfig.cmake"
    INSTALL_DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/qnx_aegis"
)
write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/qnx_aegisConfigVersion.cmake"
    VERSION "${PROJECT_VERSION}"
    COMPATIBILITY SameMajorVersion
)
install(FILES
    "${CMAKE_CURRENT_BINARY_DIR}/qnx_aegisConfig.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/qnx_aegisConfigVersion.cmake"
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/qnx_aegis"
)

if(AEGIS_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests/unit)
endif()
