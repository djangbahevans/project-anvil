#pragma once

#include "anvil/core/snippet_variables.hpp"

#include <QDateTime>

namespace anvil::ui {

std::map<std::string, std::string, std::less<>> snippet_time(const QDateTime& date);
std::string snippet_random(std::string_view name);

} // namespace anvil::ui
