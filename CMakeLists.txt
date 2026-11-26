cmake_minimum_required(VERSION 3.16)
project(GridFormLabHybrid LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Strict IEEE-754 arithmetic parity flags (no FMA contraction, no fast-math)
set(GFL_HYBRID_CXX_FLAGS
    -O3
    -ffp-contract=off
    -fno-fast-math
    -Wall
    -Wextra
    -Wno-unused-parameter
)

find_package(OpenMP)

add_library(gridform_hybrid_core STATIC
    src/math/linalg.cpp
    src/math/eig.cpp
    src/math/fd_coloring.cpp
    src/network/json_reader.cpp
    src/network/network_model.cpp
    src/network/power_flow.cpp
    src/network/case_loader.cpp
    src/devices/dc_link.cpp
    src/devices/sg_classical.cpp
    src/devices/sg_kundur6_machine.cpp
    src/devices/sg_kundur6_gov.cpp
    src/devices/sg_kundur6_exc.cpp
    src/devices/sg_kundur6_pss.cpp
    src/devices/ibr_dual.cpp
    src/devices/device_registry.cpp
    src/observers/freq_estimator.cpp
    src/observers/scr_screener.cpp
    src/observers/sssa_analyzer.cpp
    src/observers/protection_relays.cpp
    src/engine/state_transaction.cpp
    src/engine/jacobian_workspace.cpp
    src/engine/dae_integrator.cpp
    src/engine/telemetry_writer.cpp
    src/engine/study_loader.cpp
    src/engine/simulation_session.cpp
    src/methods/fixed_mode_method.cpp
    src/methods/instant_switch_method.cpp
    src/methods/external_callback_method.cpp
    src/methods/method_registry.cpp
    src/methods/adaptive_restoration/gra_angle_ref.cpp
    src/methods/adaptive_restoration/scr_recruiter.cpp
    src/methods/adaptive_restoration/severity_release.cpp
    src/methods/adaptive_restoration/sync_guard_reclose.cpp
    src/methods/adaptive_restoration/sg_redispatch.cpp
    src/methods/adaptive_restoration/freq_restore.cpp
    src/methods/adaptive_restoration/recovery_ramps.cpp
    src/methods/adaptive_restoration/adaptive_method.cpp
    src/analysis/port_splitter.cpp
    src/analysis/boundary_equilibrium.cpp
    src/analysis/gfm_gfl_ratio.cpp
)

target_include_directories(gridform_hybrid_core
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
        ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_compile_options(gridform_hybrid_core PRIVATE ${GFL_HYBRID_CXX_FLAGS})
if(OpenMP_CXX_FOUND)
    target_link_libraries(gridform_hybrid_core PUBLIC OpenMP::OpenMP_CXX)
endif()

add_library(gridform_hybrid SHARED
    src/c_api/gfl_hybrid_c_api.cpp
)
target_link_libraries(gridform_hybrid PRIVATE gridform_hybrid_core)
target_compile_definitions(gridform_hybrid PRIVATE GFL_HYBRID_EXPORTS)
target_compile_options(gridform_hybrid PRIVATE ${GFL_HYBRID_CXX_FLAGS})
set_target_properties(gridform_hybrid PROPERTIES PREFIX "" WINDOWS_EXPORT_ALL_SYMBOLS OFF)

add_executable(gfl_cli
    src/cli/main.cpp
)
target_link_libraries(gfl_cli PRIVATE gridform_hybrid_core)
target_compile_options(gfl_cli PRIVATE ${GFL_HYBRID_CXX_FLAGS})

enable_testing()

add_executable(test_math_linalg tests/cpp/test_math_linalg.cpp)
target_link_libraries(test_math_linalg PRIVATE gridform_hybrid_core)
target_compile_options(test_math_linalg PRIVATE ${GFL_HYBRID_CXX_FLAGS})
add_test(NAME test_math_linalg COMMAND test_math_linalg)

add_executable(test_network_pf tests/cpp/test_network_pf.cpp)
target_link_libraries(test_network_pf PRIVATE gridform_hybrid_core)
target_compile_options(test_network_pf PRIVATE ${GFL_HYBRID_CXX_FLAGS})
add_test(NAME test_network_pf COMMAND test_network_pf)

add_executable(test_devices_unit tests/cpp/test_devices_unit.cpp)
target_link_libraries(test_devices_unit PRIVATE gridform_hybrid_core)
target_compile_options(test_devices_unit PRIVATE ${GFL_HYBRID_CXX_FLAGS})
add_test(NAME test_devices_unit COMMAND test_devices_unit)

add_executable(test_integrators tests/cpp/test_integrators.cpp)
target_link_libraries(test_integrators PRIVATE gridform_hybrid_core)
target_compile_options(test_integrators PRIVATE ${GFL_HYBRID_CXX_FLAGS})
add_test(NAME test_integrators COMMAND test_integrators)

add_executable(test_step_api_transactions tests/cpp/test_step_api_transactions.cpp)
target_link_libraries(test_step_api_transactions PRIVATE gridform_hybrid_core)
target_compile_options(test_step_api_transactions PRIVATE ${GFL_HYBRID_CXX_FLAGS})
add_test(NAME test_step_api_transactions COMMAND test_step_api_transactions)

add_executable(test_methods_smoke tests/cpp/test_methods_smoke.cpp)
target_link_libraries(test_methods_smoke PRIVATE gridform_hybrid_core)
target_compile_options(test_methods_smoke PRIVATE ${GFL_HYBRID_CXX_FLAGS})
add_test(NAME test_methods_smoke COMMAND test_methods_smoke)

add_executable(test_gfm_gfl_boundary tests/cpp/test_gfm_gfl_boundary.cpp)
target_link_libraries(test_gfm_gfl_boundary PRIVATE gridform_hybrid_core)
target_compile_options(test_gfm_gfl_boundary PRIVATE ${GFL_HYBRID_CXX_FLAGS})
add_test(NAME test_gfm_gfl_boundary COMMAND test_gfm_gfl_boundary)

add_executable(test_pro_features tests/cpp/test_pro_features.cpp)
target_link_libraries(test_pro_features PRIVATE gridform_hybrid_core)
target_compile_options(test_pro_features PRIVATE ${GFL_HYBRID_CXX_FLAGS})
add_test(NAME test_pro_features COMMAND test_pro_features)
