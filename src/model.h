#pragma once
#include <string>
#include <vector>

enum class AccountType { Cash, Bank, Deposit };
enum class AssetType { Stock, Fund, ETF };

struct Transaction {
    std::string date;   // YYYY-MM-DD
    std::string desc;
    double amount = 0;  // + income, - expense
};

struct Account {
    int id = 0;
    std::string name;
    AccountType type = AccountType::Bank;
    double initial = 0;
    double rate = 0;        // deposits: annual interest rate in %
    std::string since;      // deposits: accrual start date (YYYY-MM-DD)
    std::vector<Transaction> txs;
    double balance() const;
    double accrued() const;  // accrued unpaid interest (deposits only)
};

struct AssetTx {
    std::string date;   // YYYY-MM-DD
    double units = 0;   // > 0 buy, < 0 sell
    double price = 0;   // execution price per unit
    double amount() const { return units * price; }
};

struct Asset {
    int id = 0;
    std::string name;
    AssetType type = AssetType::Stock;
    double units = 0;      // derived from txs by recompute()
    double avgPrice = 0;   // average purchase price, derived from txs
    double price = 0;      // current market price / NAV
    std::vector<AssetTx> txs;
    std::string isin;      // ISIN or equivalent security code
    std::string url;       // price source page: a finect.com page, typically
                            // for a Fund (fetched instead of the ISIN lookup,
                            // since it reports the security's own trading
                            // currency instead of whatever a generic ISIN
                            // search happens to resolve to); left blank for
                            // Stocks/ETFs, which are then fetched by ISIN via
                            // Yahoo instead
    // how this holding's value splits across asset classes, as percentages
    // that should add up to ~100; a plain Stock is typically 100/0/0, while a
    // Fund can mix equity and fixed income. Used to break "Funds" down into
    // sub-buckets on the (live) asset allocation view - historical Snapshots
    // keep recording just one aggregate Funds figure regardless.
    double equityPct = 100, longFixedPct = 0, shortFixedPct = 0;
    double commodityPct = 0, otherPct = 0;
    std::string priceDate;  // date price/NAV was last updated (YYYY-MM-DD), if known
    void recompute();              // rebuild units/avgPrice from the history
    double realizedGain() const;   // P/L already locked in by sells
    double value() const { return units * price; }
    double cost() const { return units * avgPrice; }
    double gain() const { return value() - cost(); }  // unrealized
    double gainPct() const { return cost() > 0 ? gain() / cost() * 100.0 : 0; }
    double totalGain() const { return gain() + realizedGain(); }
    double equityValue() const { return value() * equityPct / 100.0; }
    double longFixedValue() const { return value() * longFixedPct / 100.0; }
    double shortFixedValue() const { return value() * shortFixedPct / 100.0; }
    double commodityValue() const { return value() * commodityPct / 100.0; }
    double otherValue() const { return value() * otherPct / 100.0; }
};

// point-in-time record of the asset allocation, one per day at most
struct Snapshot {
    std::string date;  // YYYY-MM-DD
    double cash = 0, bank = 0, deposits = 0, stocks = 0, funds = 0, etfs = 0;
    double total() const { return cash + bank + deposits + stocks + funds + etfs; }
};

struct Portfolio {
    std::vector<Account> accounts;
    std::vector<Asset> assets;
    std::vector<Snapshot> snapshots;  // kept sorted by date
    int nextId = 1;

    Account* findAccount(const std::string& name);
    Asset* findAsset(const std::string& name);
    double totalByType(AccountType t) const;
    double accruedInterest() const;  // sum over all deposits
    double investmentsValue() const;
    double investmentsCost() const;
    double netWorth() const;         // includes accrued unpaid interest

    Snapshot makeSnapshot() const;   // today's allocation (deposits incl. accrued)
    void takeSnapshot();             // store it, replacing today's if it exists

    // SQLite database (implemented in store.cpp)
    bool load(const std::string& path);
    bool save(const std::string& path) const;
    // old '|'-separated msmoney.dat, only used to import it into the database
    bool loadLegacyText(const std::string& path);
    void seed();   // sample data for first run
};

std::string todayStr();
long daysBetween(const std::string& from, const std::string& to);  // to - from
std::string fmtMoney(double v);          // 1,234.56  /  -987.00
std::string fmtNum(double v, int dec);   // plain number, no separators
