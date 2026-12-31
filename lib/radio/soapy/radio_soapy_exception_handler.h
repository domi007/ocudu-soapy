// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#pragma once

#include <exception>
#include <string>
#include <utility>

namespace ocudu {

/// Runs SoapySDR calls and converts exceptions into error messages.
class radio_soapy_exception_handler
{
public:
  /// \brief Runs a callable and catches its exceptions.
  /// \return True if the callable does not throw.
  template <typename F>
  bool safe_execution(F&& task)
  {
    try {
      std::forward<F>(task)();
    } catch (const std::exception& e) {
      error_message = e.what();
      return false;
    } catch (...) {
      error_message = "Unknown exception";
      return false;
    }
    return true;
  }

  /// Returns the message of the last caught exception.
  const std::string& get_error_message() const { return error_message; }

private:
  /// Last error message.
  std::string error_message;
};

} // namespace ocudu
