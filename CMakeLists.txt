cmake_minimum_required(VERSION 4.2)
project(ROCK_PowerArmor_Interactions VERSION 0.1.0 LANGUAGES CXX)

set(COMMON_LIB_F4VR_PATH "" CACHE PATH "CommonLibF4VR source checkout")
if(NOT EXISTS "${COMMON_LIB_F4VR_PATH}/CommonLibF4/include/F4SE/F4SE.h")
  message(FATAL_ERROR "Set COMMON_LIB_F4VR_PATH to the local CommonLibF4VR checkout")
endif()
set(ENABLE_FALLOUT_F4 OFF CACHE BOOL "" FORCE)
set(ENABLE_FALLOUT_NG OFF CACHE BOOL "" FORCE)
set(ENABLE_FALLOUT_VR ON CACHE BOOL "" FORCE)
set(F4SE_SUPPORT_XBYAK OFF CACHE BOOL "" FORCE)
set(BUILD_TESTS OFF CACHE BOOL "" FORCE)
add_subdirectory("${COMMON_LIB_F4VR_PATH}/CommonLibF4" CommonLibF4 EXCLUDE_FROM_ALL)
set_property(TARGET CommonLibF4 PROPERTY INTERPROCEDURAL_OPTIMIZATION OFF)
target_compile_options(CommonLibF4 PRIVATE /wd4715)

set(ROCK_INCLUDE_DIR "" CACHE PATH "ROCK public include directory (main_projects/ROCK/include)")
if(NOT EXISTS "${ROCK_INCLUDE_DIR}/ROCK/Client.h")
  message(FATAL_ERROR "Set ROCK_INCLUDE_DIR to ROCK's public include directory")
endif()
# RPS Framework's header-only saved-form references (RPS/Runtime/SavedForm.h) for the co-save.
set(RPS_FRAMEWORK_INCLUDE_DIR "" CACHE PATH "RPS Framework include directory (RPS_Framework/include)")
if(NOT EXISTS "${RPS_FRAMEWORK_INCLUDE_DIR}/RPS/Runtime/SavedForm.h")
  message(FATAL_ERROR "Set RPS_FRAMEWORK_INCLUDE_DIR to RPS Framework's include directory")
endif()

# The authored wheel/opening motion is validated and compiled into a header at configure time.
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(GENERATED_DIR "${CMAKE_CURRENT_BINARY_DIR}/include")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
  "${CMAKE_CURRENT_SOURCE_DIR}/data/power-armor-wheel.json" "${CMAKE_CURRENT_SOURCE_DIR}/tools/build_power_armor.py")
execute_process(COMMAND "${Python3_EXECUTABLE}" -I "${CMAKE_CURRENT_SOURCE_DIR}/tools/build_power_armor.py"
  "${CMAKE_CURRENT_SOURCE_DIR}/data/power-armor-wheel.json" "${GENERATED_DIR}/PowerArmorData.h"
  COMMAND_ERROR_IS_FATAL ANY)

set(STRICT_OPTIONS /W4 /utf-8 /permissive- /Zc:__cplusplus /Zc:preprocessor)

# Engine-free wheel and transform math, shared by the plugin and its tests.
add_library(ROCKPowerArmorCore STATIC
  src/mechanism/MathTypes.h
  src/mechanism/Frame.h
  src/mechanism/Frame.cpp
  src/mechanism/PowerArmorControl.h
  src/mechanism/PowerArmorControl.cpp)
target_compile_features(ROCKPowerArmorCore PUBLIC cxx_std_23)
target_include_directories(ROCKPowerArmorCore PUBLIC src)
target_compile_options(ROCKPowerArmorCore PRIVATE ${STRICT_OPTIONS})

configure_file(cmake/version.rc.in version.rc @ONLY)
add_library(ROCK_PowerArmor_Interactions SHARED
  src/Plugin.cpp
  src/PCH.h
  src/support/Logger.h
  src/runtime/FrameScene.cpp
  src/runtime/FrameScene.h
  src/runtime/PowerArmorCollision.cpp
  src/runtime/PowerArmorCollision.h
  src/runtime/PowerArmorRuntime.cpp
  src/runtime/PowerArmorRuntime.h
  src/runtime/Serialization.cpp
  src/runtime/Serialization.h
  src/runtime/Transforms.cpp
  src/runtime/Transforms.h
  "${GENERATED_DIR}/PowerArmorData.h"
  "${CMAKE_CURRENT_BINARY_DIR}/version.rc")
target_compile_features(ROCK_PowerArmor_Interactions PRIVATE cxx_std_23)
target_compile_definitions(ROCK_PowerArmor_Interactions PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX NOMMNOSOUND UNICODE _UNICODE)
target_compile_options(ROCK_PowerArmor_Interactions PRIVATE ${STRICT_OPTIONS} /wd4715 /Zi)
target_include_directories(ROCK_PowerArmor_Interactions PRIVATE src "${GENERATED_DIR}" "${ROCK_INCLUDE_DIR}" "${RPS_FRAMEWORK_INCLUDE_DIR}")
target_link_options(ROCK_PowerArmor_Interactions PRIVATE /DEBUG:FULL)
target_link_libraries(ROCK_PowerArmor_Interactions PRIVATE ROCKPowerArmorCore CommonLibF4::CommonLibF4 shell32.lib)
target_precompile_headers(ROCK_PowerArmor_Interactions PRIVATE src/PCH.h)

# Tests: add executables whose target names contain "Tests" and register them with add_test.
# Keep a test only when it guards a real contract (see the master instructions).
enable_testing()
add_executable(PowerArmorControlTests tests/PowerArmorControlTests.cpp)
target_compile_features(PowerArmorControlTests PRIVATE cxx_std_23)
target_include_directories(PowerArmorControlTests PRIVATE "${GENERATED_DIR}")
target_link_libraries(PowerArmorControlTests PRIVATE ROCKPowerArmorCore)
add_test(NAME PowerArmorControlTests COMMAND PowerArmorControlTests)

option(POST_BUILD_COPY_PLUGIN "Deploy only this DLL and PDB" OFF)
set(COPY_PLUGIN_BASE_PATH "" CACHE PATH "MO2 mod root for this plugin")
if(POST_BUILD_COPY_PLUGIN)
  if(COPY_PLUGIN_BASE_PATH STREQUAL "")
    message(FATAL_ERROR "COPY_PLUGIN_BASE_PATH is required for deployment")
  endif()
  add_custom_command(TARGET ROCK_PowerArmor_Interactions POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${COPY_PLUGIN_BASE_PATH}/F4SE/Plugins"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "$<TARGET_FILE:ROCK_PowerArmor_Interactions>" "${COPY_PLUGIN_BASE_PATH}/F4SE/Plugins/"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "$<TARGET_PDB_FILE:ROCK_PowerArmor_Interactions>" "${COPY_PLUGIN_BASE_PATH}/F4SE/Plugins/"
    COMMENT "Deploying ROCK_PowerArmor_Interactions DLL and PDB")
endif()

# Tests share build-fast but stay out of the default build, so building and deploying the
# plugin never compiles them. Build them with `--target build_tests`, then run ctest.
function(fo4dev_collect_targets directory result)
  get_property(targets DIRECTORY "${directory}" PROPERTY BUILDSYSTEM_TARGETS)
  get_property(children DIRECTORY "${directory}" PROPERTY SUBDIRECTORIES)
  foreach(child IN LISTS children)
    cmake_path(IS_PREFIX CMAKE_SOURCE_DIR "${child}" NORMALIZE child_is_ours)
    if(child_is_ours)
      fo4dev_collect_targets("${child}" child_targets)
      list(APPEND targets ${child_targets})
    endif()
  endforeach()
  set(${result} ${targets} PARENT_SCOPE)
endfunction()
fo4dev_collect_targets("${CMAKE_SOURCE_DIR}" fo4dev_targets)
add_custom_target(build_tests)
foreach(fo4dev_target IN LISTS fo4dev_targets)
  get_target_property(fo4dev_target_type ${fo4dev_target} TYPE)
  string(TOLOWER "${fo4dev_target}" fo4dev_target_name)
  if(fo4dev_target_name MATCHES "test" AND fo4dev_target_type MATCHES "^(EXECUTABLE|STATIC_LIBRARY|OBJECT_LIBRARY)$")
    set_target_properties(${fo4dev_target} PROPERTIES EXCLUDE_FROM_ALL TRUE)
    if(fo4dev_target_type STREQUAL "EXECUTABLE")
      add_dependencies(build_tests ${fo4dev_target})
    endif()
  endif()
endforeach()
