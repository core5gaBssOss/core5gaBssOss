# ADR-0740: generates C++ DTOs + JSON serializers from the 3GPP SA5 management OpenAPI YAML
# (TS 28.550 PerfMeasJobCtrlMnS, TS 28.532 FileDataReportingMnS, TS 28.623 ComDefs; since ADR-0935
# also the provisioning of slices: TS 28.531, 28.532 ProvMnS and the NRMs of TS 28.541) with the same
# tools/sbi-codegen generator, into their own namespace `sa5_gen` -- kept apart from sbi_gen so no
# SBI type is renamed by name disambiguation. Same staging + sync pattern as
# libs/sbi-generated/CMakeLists.txt (ADR-0360); see that file for why. First consumer: the
# simulated OAM performance-data source in simulators/oam-pm.

set(SA5_CODEGEN_SCRIPT ${CMAKE_SOURCE_DIR}/tools/sbi-codegen/generate.py)
set(SA5_CODEGEN_SYNC ${CMAKE_SOURCE_DIR}/tools/sbi-codegen/sync_generated.py)
set(SA5_CODEGEN_SPECS_DIR ${CMAKE_SOURCE_DIR}/specs/5G_APIs-REL-19)
set(SA5_GENERATED_DIR ${CMAKE_BINARY_DIR}/generated/sa5_gen)
set(SA5_GENERATED_STAGING_DIR ${SA5_GENERATED_DIR}.staging)

set(SA5_CODEGEN_FILES
    TS28550_PerfMeasJobCtrlMnS.yaml
    TS28532_FileDataReportingMnS.yaml
    TS28623_ComDefs.yaml
    TS28531_NSProvMnS.yaml
    TS28531_NSSProvMnS.yaml
    TS28532_ProvMnS.yaml
    TS28541_SliceNrm.yaml
    TS28541_5GcNrm.yaml
    TS28623_SubscriptionControlNrm.yaml
)
set(SA5_CODEGEN_ARGS
    ${SA5_CODEGEN_FILES}
    --specs-dir ${SA5_CODEGEN_SPECS_DIR}
    --namespace sa5_gen
    --provenance "3GPP R19 OpenAPI (SA5 management), branch REL-19"
)

file(GLOB_RECURSE SA5_CODEGEN_TOOL_SOURCES
    ${CMAKE_SOURCE_DIR}/tools/sbi-codegen/*.py
    ${CMAKE_SOURCE_DIR}/tools/sbi-codegen/templates/*.j2
)
list(TRANSFORM SA5_CODEGEN_FILES PREPEND ${SA5_CODEGEN_SPECS_DIR}/ OUTPUT_VARIABLE SA5_SPEC_PATHS)

file(REMOVE_RECURSE ${SA5_GENERATED_STAGING_DIR})
execute_process(
    COMMAND python3 ${SA5_CODEGEN_SCRIPT} ${SA5_CODEGEN_ARGS} --out ${SA5_GENERATED_STAGING_DIR}
    RESULT_VARIABLE SA5_CODEGEN_RESULT
)
if(NOT SA5_CODEGEN_RESULT EQUAL 0)
    message(FATAL_ERROR "tools/sbi-codegen/generate.py failed for the SA5 specs (see above)")
endif()
execute_process(
    COMMAND python3 ${SA5_CODEGEN_SYNC} ${SA5_GENERATED_STAGING_DIR} ${SA5_GENERATED_DIR}
    RESULT_VARIABLE SA5_CODEGEN_SYNC_RESULT
)
if(NOT SA5_CODEGEN_SYNC_RESULT EQUAL 0)
    message(FATAL_ERROR "tools/sbi-codegen/sync_generated.py failed for the SA5 specs")
endif()

file(GLOB SA5_GENERATED_SOURCES ${SA5_GENERATED_DIR}/*.cpp)

add_custom_command(
    OUTPUT ${SA5_GENERATED_DIR}/.stamp
    COMMAND ${CMAKE_COMMAND} -E rm -rf ${SA5_GENERATED_STAGING_DIR}
    COMMAND python3 ${SA5_CODEGEN_SCRIPT} ${SA5_CODEGEN_ARGS} --out ${SA5_GENERATED_STAGING_DIR}
    COMMAND python3 ${SA5_CODEGEN_SYNC} ${SA5_GENERATED_STAGING_DIR} ${SA5_GENERATED_DIR}
    COMMAND ${CMAKE_COMMAND} -E touch ${SA5_GENERATED_DIR}/.stamp
    DEPENDS ${SA5_CODEGEN_TOOL_SOURCES} ${SA5_SPEC_PATHS} ${SA5_CODEGEN_SYNC}
    COMMENT "Regenerating SA5 management DTOs from specs/5G_APIs-REL-19 (tools/sbi-codegen)"
    VERBATIM
)
add_custom_target(sa5_codegen_run DEPENDS ${SA5_GENERATED_DIR}/.stamp)

add_library(sa5_generated STATIC ${SA5_GENERATED_SOURCES})
add_dependencies(sa5_generated sa5_codegen_run)
target_include_directories(sa5_generated PUBLIC ${SA5_GENERATED_DIR})
target_link_libraries(sa5_generated PUBLIC sbi_core)
target_compile_features(sa5_generated PUBLIC cxx_std_23)
target_compile_options(sa5_generated PRIVATE -w)
