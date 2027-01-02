# NWDAF -- TS 23.288 / TS 29.520, Phase A (ADR-0358) + Phase C (ADR-0368) + the MTLF (ADR-0369)
# + ML model accuracy monitoring (ADR-0370). Five of ten Nnwdaf services; see src/main.cpp.
# libmariadb: NWDAF reads the CHF feature store in Doris over the MySQL protocol -- its own reader
# (src/feature_store.cpp), not CHF's, since no NF includes another's private headers.
find_package(unofficial-libmariadb CONFIG REQUIRED)
# redis-plus-plus (Valkey-protocol-compatible): subscription state shared across replicas (ADR-0360).
find_package(redis++ CONFIG REQUIRED)
# onnxruntime (ADR-0369): in-process inference with the MTLF-provisioned model in the AnLF
# (src/model_runtime.cpp). Same link recipe as nfs/chf/CMakeLists.txt, for the same reason: a
# plain static link of ONNX::onnx drops operator schemas the runtime needs at session creation.
find_package(onnxruntime CONFIG REQUIRED)

add_executable(nwdaf src/main.cpp src/analytics.cpp src/location_facts.cpp src/feature_store.cpp src/usage_model.cpp src/usage_pipeline.cpp src/subscription_store.cpp src/collection_store.cpp src/qos_mon_collect.cpp src/oam_collect.cpp src/qos_sustainability.cpp src/user_data_congestion.cpp src/ue_communication.cpp src/dn_performance.cpp src/sm_congestion.cpp src/dispersion.cpp src/nsi_load.cpp src/movement_behaviour.cpp src/transfer_time.cpp src/signalling_storm.cpp src/pdu_session_traffic.cpp src/vfl_subscription_store.cpp src/ml_store.cpp src/model_runtime.cpp src/training_executor.cpp src/mtlf.cpp src/ml_consumer.cpp src/accuracy_monitor.cpp src/fl_client.cpp src/fl_server.cpp src/li_poi.cpp)
# ADR-0885: the queries that turn charging records into features are compiled in; the files are the
# one source, also for tools/chf-features.
file(READ ${CMAKE_SOURCE_DIR}/nfs/chf/usage_extract.sql NWDAF_USAGE_EXTRACT_SQL)
file(READ ${CMAKE_SOURCE_DIR}/nfs/chf/feature_extract.sql NWDAF_FEATURE_EXTRACT_SQL)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    ${CMAKE_SOURCE_DIR}/nfs/chf/usage_extract.sql ${CMAKE_SOURCE_DIR}/nfs/chf/feature_extract.sql)
configure_file(src/feature_sql.hpp.in ${CMAKE_CURRENT_BINARY_DIR}/feature_sql.hpp @ONLY)
target_include_directories(nwdaf PRIVATE ${CMAKE_CURRENT_BINARY_DIR})
target_link_libraries(nwdaf PRIVATE sbi_core sbi_generated sa5_generated nf_config li_core li_poi unofficial::libmariadb redis++::redis++_static onnxruntime::onnxruntime "$<LINK_LIBRARY:WHOLE_ARCHIVE,ONNX::onnx>")
target_compile_definitions(nwdaf PRIVATE CERTS_DIR="${CMAKE_SOURCE_DIR}/certs" CONFIG_DIR="${CMAKE_SOURCE_DIR}/config" NWDAF_TRAINING_DIR="${CMAKE_SOURCE_DIR}/nfs/nwdaf/training")

# ADR-0471: the federated-learning Python modules (numpy only). Registered only when the configure-time
# Python can import numpy, so a machine without it builds the NWDAF but does not silently run a
# broken test; the status line says which happened.
find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND)
    execute_process(COMMAND ${Python3_EXECUTABLE} -c "import numpy"
                    RESULT_VARIABLE NWDAF_FL_NUMPY_RC OUTPUT_QUIET ERROR_QUIET)
    if(NWDAF_FL_NUMPY_RC EQUAL 0)
        add_test(NAME nwdaf_fl_python_tests
                 COMMAND ${Python3_EXECUTABLE} -W ignore -m unittest test_fl
                 WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/training)
    else()
        message(STATUS "nwdaf: numpy not importable by ${Python3_EXECUTABLE}; nwdaf_fl_python_tests NOT registered")
    endif()
else()
    message(STATUS "nwdaf: no Python3 interpreter; nwdaf_fl_python_tests NOT registered")
endif()
