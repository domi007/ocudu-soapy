# SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
# SPDX-License-Identifier: BSD-3-Clause-Open-MPI

add_library(ocudu_radio_soapy STATIC
        radio_config_soapy_validator.cpp
        radio_factory_soapy_impl.cpp
        radio_session_soapy_impl.cpp
        radio_soapy_device_args.cpp
        radio_soapy_rx_stream.cpp
        radio_soapy_tx_stream.cpp)

target_include_directories(ocudu_radio_soapy SYSTEM PUBLIC ${SoapySDR_INCLUDE_DIRS})
target_link_libraries(ocudu_radio_soapy PUBLIC ${SoapySDR_LIBRARIES} fmt ocudulog ocudu_support ocuduvec)

add_to_exported_libs(ocudu_radio_soapy)
