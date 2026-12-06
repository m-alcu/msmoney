#pragma once
// SQLite persistence: everything msmoney keeps on disk lives in one database
// file (msmoney.db) - the portfolio (accounts, movements, assets, trades,
// snapshots) plus each Finect asset's cached daily price history. Portfolio's
// own load()/save() (model.h) are implemented in store.cpp on top of it.
#include <string>
#include <utility>
#include <vector>

struct Portfolio;

using PriceSeries = std::vector<std::pair<std::string, double>>;  // (YYYY-MM-DD, price)

// the key a price history is stored under: the asset's ISIN reduced to its
// alphanumeric characters (the same name the old <ISIN>.dat files used)
std::string historyKey(const std::string& isin);

// price history of one asset (key = historyKey(isin)); all best-effort and
// return false on any database error
bool hasPriceHistory(const std::string& dbPath, const std::string& key);
bool loadPriceHistory(const std::string& dbPath, const std::string& key, PriceSeries& out);
bool replacePriceHistory(const std::string& dbPath, const std::string& key,
                         const PriceSeries& series);
// adds one point unless that date is already recorded
bool addPricePoint(const std::string& dbPath, const std::string& key,
                   const std::string& date, double price);

// one-time import of the old text files: if dbPath doesn't exist yet but
// legacyDat (the old msmoney.dat) does, its contents plus every <KEY>.dat
// price-history file next to it are written into a new dbPath. The old files
// are left untouched. Returns true if an import happened; *summary describes it.
bool migrateLegacyFiles(const std::string& dbPath, const std::string& legacyDat,
                        std::string* summary);
