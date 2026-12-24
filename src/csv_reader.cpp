#include "csv_reader.hpp"

#include <algorithm>
#include <format>
#include <stdexcept>
#include <utility>

namespace signalforge {
namespace {

std::vector<std::vector<std::string>> parse(const std::string& name, std::string_view text) {
  std::vector<std::vector<std::string>> records;
  std::vector<std::string> record;
  std::string field;
  bool quoted = false;
  const auto end_record = [&] {
    record.push_back(std::exchange(field, {}));
    // A blank line is not a record.
    if (record.size() > 1 || !record.front().empty()) records.push_back(record);
    record.clear();
  };
  for (std::size_t i = 0; i < text.size(); ++i) {
    const char c = text[i];
    if (quoted) {
      if (c != '"') {
        field += c;
      } else if (i + 1 < text.size() && text[i + 1] == '"') {
        field += '"';
        ++i;
      } else {
        quoted = false;
      }
    } else if (c == '"') {
      quoted = true;
    } else if (c == ',') {
      record.push_back(std::exchange(field, {}));
    } else if (c == '\n') {
      end_record();
    } else if (c != '\r') {
      field += c;
    }
  }
  if (quoted) throw std::runtime_error(name + " ends inside a quoted field");
  if (!field.empty() || !record.empty()) end_record();
  return records;
}

}  // namespace

CsvTable::CsvTable(std::string name, std::string_view text) : name_{std::move(name)} {
  rows_ = parse(name_, text);
  if (rows_.empty()) throw std::runtime_error(name_ + " is empty");
  header_ = std::move(rows_.front());
  rows_.erase(rows_.begin());
  for (std::size_t row = 0; row < rows_.size(); ++row) {
    if (rows_[row].size() != header_.size()) {
      throw std::runtime_error(std::format("{} has {} fields instead of {}", where(row),
                                           rows_[row].size(), header_.size()));
    }
  }
}

std::size_t CsvTable::column(std::string_view header) const {
  const auto found = std::ranges::find(header_, header);
  if (found == header_.end()) {
    throw std::runtime_error(std::format("{} has no column {}", name_, header));
  }
  return static_cast<std::size_t>(found - header_.begin());
}

std::string CsvTable::where(std::size_t row) const {
  return std::format("{} line {}", name_, row + 2);
}

}  // namespace signalforge
