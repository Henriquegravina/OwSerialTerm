find_package(Qt6 REQUIRED COMPONENTS Test)

add_executable(test_colorizer test_colorizer.cpp)
target_link_libraries(test_colorizer PRIVATE owserial_core Qt6::Test)
add_test(NAME colorizer COMMAND test_colorizer)

add_executable(test_signalsequence test_signalsequence.cpp)
target_link_libraries(test_signalsequence PRIVATE owserial_core Qt6::Test)
add_test(NAME signalsequence COMMAND test_signalsequence)

add_executable(test_endtoend test_endtoend.cpp)
target_link_libraries(test_endtoend PRIVATE owserial_core Qt6::Test util)
target_compile_definitions(test_endtoend PRIVATE OWSTERM_PATH="$<TARGET_FILE:owsterm>")
add_dependencies(test_endtoend owsterm)
add_test(NAME endtoend COMMAND test_endtoend)
owserial_embed_translations(test_endtoend)
set_tests_properties(endtoend PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

add_executable(test_i18n test_i18n.cpp)
target_link_libraries(test_i18n PRIVATE owserial_core Qt6::Test)
target_compile_definitions(test_i18n PRIVATE TRANSLATIONS_DIR="${PROJECT_SOURCE_DIR}/translations")
owserial_embed_translations(test_i18n)
add_test(NAME i18n COMMAND test_i18n)
