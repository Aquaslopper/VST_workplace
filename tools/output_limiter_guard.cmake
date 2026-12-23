get_filename_component(OUTPUT_LIMITER_GUARD_ROOT "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)

add_executable(OutputLimiterGuard
    "${CMAKE_CURRENT_LIST_DIR}/output_limiter_guard.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/output_safety_checks.h"
)
target_compile_features(OutputLimiterGuard PRIVATE cxx_std_17)
set_target_properties(OutputLimiterGuard PROPERTIES EXCLUDE_FROM_ALL TRUE)
add_custom_target(check_output_limiters ALL
    COMMAND $<TARGET_FILE:OutputLimiterGuard> --self-test
    COMMAND $<TARGET_FILE:OutputLimiterGuard> --check
        "${OUTPUT_LIMITER_GUARD_ROOT}/plugins"
        "${OUTPUT_LIMITER_GUARD_ROOT}/shared/source"
    DEPENDS OutputLimiterGuard
    WORKING_DIRECTORY "${OUTPUT_LIMITER_GUARD_ROOT}"
    COMMENT "Checking active DSP for hidden limiters and missing safety protections (AGENTS.md section 7)"
    VERBATIM
)

enable_testing()
add_test(NAME output_limiter_guard COMMAND OutputLimiterGuard --self-test)
add_test(NAME output_limiter_active_scan COMMAND OutputLimiterGuard --check
    "${OUTPUT_LIMITER_GUARD_ROOT}/plugins"
    "${OUTPUT_LIMITER_GUARD_ROOT}/shared/source"
)
