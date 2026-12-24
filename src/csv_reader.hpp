#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace signalforge {

// A CSV file with a header row, held in memory. Fields may be quoted.
class CsvTable {
 public:
  // `name` is used in error messages. Throws std::runtime_error if there is no header or a row has
  // the wrong number of fields.
  CsvTable(std::string name, std::string_view text);

  std::size_t rows() const { return rows_.size(); }
  // Throws std::runtime_error if there is no such column.
  std::size_t column(std::string_view header) const;
  const std::string& at(std::size_t row, std::size_t column) const { return rows_[row][column]; }

  // For error messages, such as "stocks.csv line 12". Assumes no line breaks inside fields.
  std::string where(std::size_t row) const;

 private:
  std::string name_;
  std::vector<std::string> header_;
  std::vector<std::vector<std::string>> rows_;
};

}  // namespace signalforge
