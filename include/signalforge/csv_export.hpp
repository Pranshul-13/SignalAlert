#pragma once

#include <filesystem>
#include <string>
#include <string_view>

#include "signalforge/models.hpp"
#include "signalforge/synthetic_market.hpp"

namespace signalforge {

// Writes one CSV file per table, plus manifest.json with the config, row counts and a hash of the
// CSV contents. Creates the directory if needed and replaces files of the same name.
//
// Returns the hash. Throws std::runtime_error if a file can't be written.
std::string export_csv(const MarketData& data, const SyntheticMarketConfig& config,
                       const std::filesystem::path& directory);

// The same for data that was not generated. The manifest gives the source instead of a config.
std::string export_csv(const MarketData& data, std::string_view source,
                       const std::filesystem::path& directory);

}  // namespace signalforge
