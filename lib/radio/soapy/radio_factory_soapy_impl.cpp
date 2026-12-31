// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#include "radio_factory_soapy_impl.h"
#include "radio_config_soapy_validator.h"
#include "radio_session_soapy_impl.h"

using namespace ocudu;

const radio_configuration::validator& radio_factory_soapy_impl::get_configuration_validator() const
{
  static const radio_config_soapy_validator validator;
  return validator;
}

std::unique_ptr<radio_session> radio_factory_soapy_impl::create(const radio_configuration::radio& config,
                                                                task_executor&                    async_task_executor,
                                                                radio_event_notifier&             notifier)
{
  if (!get_configuration_validator().is_configuration_valid(config)) {
    return nullptr;
  }

  auto session = std::make_unique<radio_session_soapy_impl>(config, async_task_executor, notifier);
  if (!session->is_successful()) {
    return nullptr;
  }
  return session;
}
