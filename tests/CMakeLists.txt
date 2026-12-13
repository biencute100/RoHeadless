# CTest registration for self-contained C++ unit test suites (doctest).

add_library(doctest INTERFACE)
target_include_directories(doctest INTERFACE "${CMAKE_SOURCE_DIR}/third_party/doctest")
target_include_directories(doctest INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}")

find_path(NLOHMANN_JSON_INCLUDE_DIR nlohmann/json.hpp REQUIRED)

add_executable(unit_runtime unit/unit_runtime.cpp)
target_link_libraries(unit_runtime PRIVATE challenge_core doctest)
add_test(NAME unit-runtime COMMAND unit_runtime)

add_executable(unit_profile unit/unit_profile.cpp)
target_link_libraries(unit_profile PRIVATE challenge_core doctest)
add_test(NAME unit-profile COMMAND unit_profile)

add_executable(unit_batch unit/unit_batch.cpp)
target_link_libraries(unit_batch PRIVATE rbx_solve doctest)
add_test(NAME unit-batch COMMAND unit_batch)

add_executable(unit_send unit/unit_send.cpp)
target_link_libraries(unit_send PRIVATE rbx_raknet doctest)
add_test(NAME unit-send COMMAND unit_send)

add_executable(unit_exec unit/unit_exec.cpp)
target_link_libraries(unit_exec PRIVATE challenge_core rbx_solve rbx_join doctest)
add_test(NAME unit-exec COMMAND unit_exec)

add_executable(unit_engine unit/unit_engine.cpp)
target_include_directories(unit_engine PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../client/src")
target_link_libraries(unit_engine PRIVATE challenge_core rbx_solve rbx_join rbx_raknet rbx_view doctest)
target_compile_definitions(unit_engine PRIVATE REPO_ROOT="${CMAKE_SOURCE_DIR}")
add_test(NAME unit-engine COMMAND unit_engine)

add_executable(unit_audio unit/unit_audio.cpp)
target_include_directories(unit_audio PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../client/src")
target_link_libraries(unit_audio PRIVATE rbx_audio challenge_core doctest)
add_test(NAME unit-audio COMMAND unit_audio)

add_executable(unit_join unit/unit_join.cpp)
target_include_directories(unit_join PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../client/src"
    "${NLOHMANN_JSON_INCLUDE_DIR}")
target_link_libraries(unit_join PRIVATE rbx_raknet doctest)
add_test(NAME unit-join COMMAND unit_join)

add_executable(unit_features unit/unit_features.cpp)
target_include_directories(unit_features PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../client/src"
    "${NLOHMANN_JSON_INCLUDE_DIR}")
target_link_libraries(unit_features PRIVATE doctest)
add_test(NAME unit-features COMMAND unit_features)

add_executable(unit_physics unit/unit_physics.cpp)
target_include_directories(unit_physics PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../client/src")
target_link_libraries(unit_physics PRIVATE rbx_local_player rbx_physics doctest)
add_test(NAME unit-physics COMMAND unit_physics)

add_executable(unit_camera unit/unit_camera.cpp)
target_include_directories(unit_camera PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../client/src")
target_link_libraries(unit_camera PRIVATE rbx_camera rbx_physics doctest)
add_test(NAME unit-camera COMMAND unit_camera)

add_executable(unit_gui unit/unit_gui.cpp)
target_include_directories(unit_gui PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../client/src")
target_link_libraries(unit_gui PRIVATE challenge_core doctest)
add_test(NAME unit-gui COMMAND unit_gui)

add_executable(unit_audit unit/unit_audit.cpp)
target_include_directories(unit_audit PRIVATE "${NLOHMANN_JSON_INCLUDE_DIR}")
target_link_libraries(unit_audit PRIVATE challenge_core doctest)
add_test(NAME unit-audit COMMAND unit_audit)

add_executable(unit_replicate unit/unit_replicate.cpp)
target_include_directories(unit_replicate PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../client/src")
target_link_libraries(unit_replicate PRIVATE rbx_solve doctest)
target_compile_definitions(unit_replicate PRIVATE REPO_ROOT="${CMAKE_SOURCE_DIR}")
add_test(NAME unit-replicate COMMAND unit_replicate)

add_executable(unit_rupp unit/unit_rupp.cpp)
target_include_directories(unit_rupp PRIVATE "${CMAKE_SOURCE_DIR}/client/src")
target_link_libraries(unit_rupp PRIVATE doctest)
target_compile_definitions(unit_rupp PRIVATE REPO_ROOT="${CMAKE_SOURCE_DIR}")
add_test(NAME unit-rupp COMMAND unit_rupp)

add_executable(unit_fuzzregress unit/unit_fuzzregress.cpp)
target_link_libraries(unit_fuzzregress PRIVATE rbx_solve doctest)
target_compile_definitions(unit_fuzzregress PRIVATE REPO_ROOT="${CMAKE_SOURCE_DIR}")
add_test(NAME unit-fuzzregress COMMAND unit_fuzzregress)
