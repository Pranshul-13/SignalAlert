#pragma once

#include <array>
#include <cstddef>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include "signalforge/models.hpp"
#include "signalforge/point_in_time.hpp"

namespace signalforge {

// The rules, with the reason for each, are in docs/ranking.md.

enum class FactorGroup { kFundamentals, kMomentum, kValuation, kRisk };
inline constexpr std::size_t kGroupCount = 4;
inline constexpr std::array<std::string_view, kGroupCount> kGroupNames{"fundamentals", "momentum",
                                                                       "valuation", "risk"};

struct Factor {
  std::string_view name;
  FactorGroup group;
};
inline constexpr std::size_t kFactorCount = 18;
inline constexpr std::array<Factor, kFactorCount> kFactors{{
    {"net_margin", FactorGroup::kFundamentals},
    {"revenue_growth", FactorGroup::kFundamentals},
    {"earnings_growth", FactorGroup::kFundamentals},
    {"return_on_equity", FactorGroup::kFundamentals},
    {"cash_flow_margin", FactorGroup::kFundamentals},
    {"low_debt", FactorGroup::kFundamentals},
    {"return_5d", FactorGroup::kMomentum},
    {"return_21d", FactorGroup::kMomentum},
    {"return_63d", FactorGroup::kMomentum},
    {"trend_50d", FactorGroup::kMomentum},
    {"rsi_14d", FactorGroup::kMomentum},
    {"earnings_yield", FactorGroup::kValuation},
    {"sales_yield", FactorGroup::kValuation},
    {"cash_flow_yield", FactorGroup::kValuation},
    {"low_volatility", FactorGroup::kRisk},
    {"low_beta", FactorGroup::kRisk},
    {"low_drawdown", FactorGroup::kRisk},
    {"liquidity", FactorGroup::kRisk},
}};

// In FactorGroup order. Only the proportions matter.
using GroupValues = std::array<double, kGroupCount>;
inline constexpr GroupValues kDefaultWeights{35, 29, 24, 12};

struct RankedSecurity {
  SecurityId security;
  std::array<std::optional<double>, kFactorCount> values;  // Higher is better.
  std::array<double, kFactorCount> percentiles{};          // 0 to 100, and 50 if missing.
  GroupValues groups{};                                    // Mean percentile of each group.
};

// Scores the given securities against each other. Leaves out any without enough history or recent
// statements, and keeps the order of the rest. Each must have traded on the day of the view.
std::vector<RankedSecurity> score_factors(const MarketView& view,
                                          std::span<const SecurityId> securities);

// Weighted mean of the group scores, 0 to 100.
double composite_score(const GroupValues& groups, const GroupValues& weights);

// 0 for the lowest value and 100 for the highest. Equal values share a percentile, and missing ones
// get 50.
std::vector<double> percentiles(std::span<const std::optional<double>> values);

// Pearson correlation of the two sets of percentiles. Zero if it is undefined.
double rank_correlation(std::span<const double> a, std::span<const double> b);

// Total return since a decision: from the first open after that day to the latest close known.
double return_since(const MarketView& view, SecurityId id, Date decided);

}  // namespace signalforge
