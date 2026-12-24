#include "file_util.hpp"

#include <fstream>
#include <iterator>
#include <stdexcept>

namespace signalforge {

void write_file(const std::filesystem::path& path, std::string_view text) {
  std::ofstream file{path, std::ios::binary};
  file.write(text.data(), static_cast<std::streamsize>(text.size()));
  file.close();
  if (!file) throw std::runtime_error("cannot write " + path.string());
}

std::string read_file(const std::filesystem::path& path) {
  std::ifstream file{path, std::ios::binary};
  if (!file) throw std::runtime_error("cannot read " + path.string());
  std::string text{std::istreambuf_iterator<char>{file}, {}};
  if (file.bad()) throw std::runtime_error("cannot read " + path.string());
  return text;
}

std::string_view action_name(CorporateActionType type) {
  switch (type) {
    case CorporateActionType::kSplit:
      return "split";
    case CorporateActionType::kCashDividend:
      return "cash_dividend";
    case CorporateActionType::kCashMerger:
      return "cash_merger";
    case CorporateActionType::kBankruptcy:
      return "bankruptcy";
  }
  throw std::logic_error("unknown corporate action type");
}

}  // namespace signalforge
