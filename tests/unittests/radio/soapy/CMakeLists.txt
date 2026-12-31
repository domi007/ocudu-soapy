# SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
# SPDX-License-Identifier: BSD-3-Clause-Open-MPI

add_executable(radio_soapy_test radio_soapy_test.cpp)
target_link_libraries(radio_soapy_test ocudu_radio_soapy ocudu_support GTest::gtest GTest::gtest_main)
target_include_directories(radio_soapy_test PRIVATE ${CMAKE_SOURCE_DIR}/lib/radio/soapy)
add_test(radio_soapy_test radio_soapy_test)

add_executable(radio_config_soapy_validator_test radio_config_soapy_validator_test.cpp)
target_link_libraries(radio_config_soapy_validator_test ocudu_radio_soapy GTest::gtest GTest::gtest_main)
target_include_directories(radio_config_soapy_validator_test PRIVATE ${CMAKE_SOURCE_DIR}/lib/radio/soapy)
add_test(radio_config_soapy_validator_test radio_config_soapy_validator_test)
