#pragma once

#include <string>
#include <vector>

#include "signalforge/models.hpp"

namespace signalforge {

// Checks ordering, price sanity, listing dates, ticker ownership and publication times.
// Returns one message per problem, or an empty vector if the data is consistent.
std::vector<std::string> validate(const MarketData& data);

}  // namespace signalforge
