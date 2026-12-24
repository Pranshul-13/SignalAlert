#pragma once

#include <filesystem>
#include <string_view>

#include "signalforge/models.hpp"

namespace signalforge {

// Throws std::runtime_error if the file can't be written.
void write_file(const std::filesystem::path& path, std::string_view text);

std::string_view action_name(CorporateActionType type);

}  // namespace signalforge
