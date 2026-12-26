#pragma once

#include <cstddef>
#include <map>
#include <span>
#include <vector>

#include "signalforge/backtester.hpp"
#include "signalforge/point_in_time.hpp"
#include "signalforge/ranking.hpp"

namespace signalforge {

// Factor scores for a set of decision dates, computed once and shared by many backtests. Scores
// depend on the date and on which securities are eligible, but not on weights, positions or costs.
//
// Each date is scored from its own point-in-time view, so a backtest sees exactly what it would
// have computed itself. Read-only after construction, so threads can share it.
class FactorTable {
 public:
  struct Scores {
    std::vector<SecurityId> eligible;
    std::vector<RankedSecurity> ranked;
  };

  // `config` decides which securities are eligible. Throws std::invalid_argument if it is out of
  // range.
  FactorTable(const PointInTimeStore& store, const std::vector<Date>& dates,
              const BacktestConfig& config, int threads);

  // Throws std::out_of_range for a date that was not asked for.
  const Scores& at(Date date) const { return scores_.at(date); }
  std::size_t size() const { return scores_.size(); }

 private:
  std::map<Date, Scores> scores_;
};

// These rank like kRanking and kEqual in strategy.hpp, but look the factors up. They throw
// std::logic_error if a backtest's eligible securities differ from the table's. The table must
// outlive them.
Ranker table_ranking(const FactorTable& table, const GroupValues& weights);
Ranker table_equal_ranking(const FactorTable& table);

}  // namespace signalforge
