#include "signalforge/backtest_export.hpp"

#include <format>
#include <iterator>

#include "file_util.hpp"

namespace signalforge {

BacktestTables to_csv(const BacktestResult& result) {
  BacktestTables tables;
  tables.orders = "decided,security_id,shares,average_daily_shares\n";
  for (const Order& o : result.orders) {
    std::format_to(std::back_inserter(tables.orders), "{},{},{},{}\n", format_date(o.decided),
                   o.security.value, o.shares, o.average_daily_shares);
  }
  tables.fills = "date,security_id,shares,open,price\n";
  for (const Fill& f : result.fills) {
    std::format_to(std::back_inserter(tables.fills), "{},{},{},{},{}\n", format_date(f.date),
                   f.security.value, f.shares, f.open, f.price);
  }
  tables.actions = "date,security_id,type,shares_before,shares_after,cash\n";
  for (const ActionEffect& a : result.actions) {
    std::format_to(std::back_inserter(tables.actions), "{},{},{},{},{},{}\n", format_date(a.date),
                   a.security.value, action_name(a.type), a.shares_before, a.shares_after, a.cash);
  }
  tables.days = "date,cash,holdings,equity\n";
  for (const DailyValue& d : result.days) {
    std::format_to(std::back_inserter(tables.days), "{},{},{},{}\n", format_date(d.date), d.cash,
                   d.holdings, d.equity);
  }
  return tables;
}

void export_backtest(const BacktestResult& result, const BacktestConfig& config,
                     const std::filesystem::path& directory) {
  std::filesystem::create_directories(directory);
  const BacktestTables tables = to_csv(result);
  write_file(directory / "orders.csv", tables.orders);
  write_file(directory / "fills.csv", tables.fills);
  write_file(directory / "action_effects.csv", tables.actions);
  write_file(directory / "equity.csv", tables.days);
  write_file(directory / "backtest.json",
             std::format(R"({{
  "initial_cash": {},
  "positions": {},
  "rebalance_days": {},
  "cash_buffer": {},
  "half_spread": {},
  "impact": {},
  "max_participation": {},
  "delisting_loss": {},
  "volume_window": {},
  "min_price": {},
  "min_dollar_volume": {}
}}
)",
                         config.initial_cash, config.positions, config.rebalance_days,
                         config.cash_buffer, config.half_spread, config.impact,
                         config.max_participation, config.delisting_loss, config.volume_window,
                         config.min_price, config.min_dollar_volume));
}

}  // namespace signalforge
