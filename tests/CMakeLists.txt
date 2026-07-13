add_executable(tkv_tests test_engine.cpp)
target_link_libraries(tkv_tests tkv_core)
add_test(NAME EngineCorrectness COMMAND tkv_tests)
