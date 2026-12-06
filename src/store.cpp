// SQLite persistence (see store.h). The database is opened per operation:
// the data is tiny and saves are infrequent, so there's no long-lived
// connection to manage. journal_mode stays at the default DELETE so that, at
// rest, the data is exactly one file (no -wal/-shm side files) - friendly to
// a data_root inside a synced folder.
#include "store.h"
#include <sqlite3.h>
#include <cctype>
#include <filesystem>
#include <fstream>
#include "model.h"

namespace fs = std::filesystem;

namespace {

constexpr int kSchemaVersion = 1;

const char* kSchema = R"SQL(
CREATE TABLE IF NOT EXISTS meta(
    key   TEXT PRIMARY KEY,
    value TEXT NOT NULL
);
CREATE TABLE IF NOT EXISTS accounts(
    id      INTEGER PRIMARY KEY,
    pos     INTEGER NOT NULL,           -- display order
    name    TEXT NOT NULL,
    type    INTEGER NOT NULL,           -- 0 cash, 1 bank, 2 deposit
    initial REAL NOT NULL DEFAULT 0,
    rate    REAL NOT NULL DEFAULT 0,    -- deposits: annual %
    since   TEXT NOT NULL DEFAULT ''    -- deposits: accrual start
);
CREATE TABLE IF NOT EXISTS movements(
    account_id INTEGER NOT NULL REFERENCES accounts(id) ON DELETE CASCADE,
    pos        INTEGER NOT NULL,
    date       TEXT NOT NULL,
    descr      TEXT NOT NULL DEFAULT '',
    amount     REAL NOT NULL,
    PRIMARY KEY(account_id, pos)
);
CREATE TABLE IF NOT EXISTS assets(
    id              INTEGER PRIMARY KEY,
    pos             INTEGER NOT NULL,
    name            TEXT NOT NULL,
    type            INTEGER NOT NULL,   -- 0 stock, 1 fund, 2 ETF
    units           REAL NOT NULL DEFAULT 0,
    avg_price       REAL NOT NULL DEFAULT 0,
    price           REAL NOT NULL DEFAULT 0,
    isin            TEXT NOT NULL DEFAULT '',
    url             TEXT NOT NULL DEFAULT '',
    equity_pct      REAL NOT NULL DEFAULT 100,
    long_fixed_pct  REAL NOT NULL DEFAULT 0,
    short_fixed_pct REAL NOT NULL DEFAULT 0,
    commodity_pct   REAL NOT NULL DEFAULT 0,
    other_pct       REAL NOT NULL DEFAULT 0,
    price_date      TEXT NOT NULL DEFAULT ''
);
CREATE TABLE IF NOT EXISTS trades(
    asset_id INTEGER NOT NULL REFERENCES assets(id) ON DELETE CASCADE,
    pos      INTEGER NOT NULL,
    date     TEXT NOT NULL DEFAULT '',  -- '' = opening position
    units    REAL NOT NULL,             -- > 0 buy, < 0 sell
    price    REAL NOT NULL,
    PRIMARY KEY(asset_id, pos)
);
CREATE TABLE IF NOT EXISTS snapshots(
    date     TEXT PRIMARY KEY,
    cash     REAL NOT NULL DEFAULT 0,
    bank     REAL NOT NULL DEFAULT 0,
    deposits REAL NOT NULL DEFAULT 0,
    stocks   REAL NOT NULL DEFAULT 0,
    funds    REAL NOT NULL DEFAULT 0,
    etfs     REAL NOT NULL DEFAULT 0
);
CREATE TABLE IF NOT EXISTS price_history(
    key   TEXT NOT NULL,                -- historyKey(isin)
    date  TEXT NOT NULL,
    price REAL NOT NULL,
    PRIMARY KEY(key, date)
) WITHOUT ROWID;
)SQL";

// RAII connection + prepared statement helpers
class Db {
public:
    // create=false: fail if the file doesn't exist
    Db(const std::string& path, bool create) {
        int flags = SQLITE_OPEN_READWRITE | (create ? SQLITE_OPEN_CREATE : 0);
        if (!create && !fs::exists(path)) return;
        if (sqlite3_open_v2(path.c_str(), &db_, flags, nullptr) != SQLITE_OK) {
            sqlite3_close(db_);
            db_ = nullptr;
            return;
        }
        sqlite3_busy_timeout(db_, 3000);
        exec("PRAGMA foreign_keys=ON");
        if (!exec(kSchema)) {
            sqlite3_close(db_);
            db_ = nullptr;
            return;
        }
        exec(("INSERT OR IGNORE INTO meta(key,value) VALUES('schema_version','" +
              std::to_string(kSchemaVersion) + "')").c_str());
    }
    ~Db() { sqlite3_close(db_); }
    Db(const Db&) = delete;
    Db& operator=(const Db&) = delete;
    bool ok() const { return db_ != nullptr; }
    sqlite3* get() const { return db_; }
    bool exec(const char* sql) {
        return sqlite3_exec(db_, sql, nullptr, nullptr, nullptr) == SQLITE_OK;
    }

private:
    sqlite3* db_ = nullptr;
};

class Stmt {
public:
    Stmt(const Db& db, const char* sql) {
        if (sqlite3_prepare_v2(db.get(), sql, -1, &st_, nullptr) != SQLITE_OK) st_ = nullptr;
    }
    ~Stmt() { sqlite3_finalize(st_); }
    Stmt(const Stmt&) = delete;
    Stmt& operator=(const Stmt&) = delete;
    bool ok() const { return st_ != nullptr; }
    Stmt& bind(int i, int v) { sqlite3_bind_int(st_, i, v); return *this; }
    Stmt& bind(int i, double v) { sqlite3_bind_double(st_, i, v); return *this; }
    Stmt& bind(int i, const std::string& v) {
        sqlite3_bind_text(st_, i, v.c_str(), (int)v.size(), SQLITE_TRANSIENT);
        return *this;
    }
    bool step() { return sqlite3_step(st_) == SQLITE_ROW; }
    // run a write statement once, then reset for re-use with new bindings
    bool run() {
        int rc = sqlite3_step(st_);
        sqlite3_reset(st_);
        sqlite3_clear_bindings(st_);
        return rc == SQLITE_DONE;
    }
    int i(int c) const { return sqlite3_column_int(st_, c); }
    double d(int c) const { return sqlite3_column_double(st_, c); }
    std::string s(int c) const {
        const unsigned char* t = sqlite3_column_text(st_, c);
        return t ? (const char*)t : "";
    }

private:
    sqlite3_stmt* st_ = nullptr;
};

}  // namespace

// ---- portfolio ---------------------------------------------------------------

bool Portfolio::load(const std::string& path) {
    Db db(path, false);
    if (!db.ok()) return false;
    Portfolio p;

    Stmt qa(db, "SELECT id,name,type,initial,rate,since FROM accounts ORDER BY pos");
    Stmt qm(db, "SELECT account_id,date,descr,amount FROM movements ORDER BY account_id,pos");
    Stmt qs(db,
            "SELECT id,name,type,units,avg_price,price,isin,url,equity_pct,long_fixed_pct,"
            "short_fixed_pct,commodity_pct,other_pct,price_date FROM assets ORDER BY pos");
    Stmt qt(db, "SELECT asset_id,date,units,price FROM trades ORDER BY asset_id,pos");
    Stmt qn(db,
            "SELECT date,cash,bank,deposits,stocks,funds,etfs FROM snapshots ORDER BY date");
    Stmt qi(db, "SELECT value FROM meta WHERE key='next_id'");
    if (!qa.ok() || !qm.ok() || !qs.ok() || !qt.ok() || !qn.ok() || !qi.ok()) return false;

    while (qa.step()) {
        Account a;
        a.id = qa.i(0);
        a.name = qa.s(1);
        a.type = (AccountType)qa.i(2);
        a.initial = qa.d(3);
        a.rate = qa.d(4);
        a.since = qa.s(5);
        p.accounts.push_back(a);
        p.nextId = std::max(p.nextId, a.id + 1);
    }
    while (qm.step())
        for (auto& a : p.accounts)
            if (a.id == qm.i(0)) a.txs.push_back({qm.s(1), qm.s(2), qm.d(3)});
    while (qs.step()) {
        Asset s;
        s.id = qs.i(0);
        s.name = qs.s(1);
        s.type = (AssetType)qs.i(2);
        s.units = qs.d(3);
        s.avgPrice = qs.d(4);
        s.price = qs.d(5);
        s.isin = qs.s(6);
        s.url = qs.s(7);
        s.equityPct = qs.d(8);
        s.longFixedPct = qs.d(9);
        s.shortFixedPct = qs.d(10);
        s.commodityPct = qs.d(11);
        s.otherPct = qs.d(12);
        s.priceDate = qs.s(13);
        p.assets.push_back(s);
        p.nextId = std::max(p.nextId, s.id + 1);
    }
    while (qt.step())
        for (auto& s : p.assets)
            if (s.id == qt.i(0)) s.txs.push_back({qt.s(1), qt.d(2), qt.d(3)});
    while (qn.step()) {
        Snapshot s;
        s.date = qn.s(0);
        s.cash = qn.d(1);
        s.bank = qn.d(2);
        s.deposits = qn.d(3);
        s.stocks = qn.d(4);
        s.funds = qn.d(5);
        s.etfs = qn.d(6);
        p.snapshots.push_back(s);
    }
    // ids of deleted records are never re-used
    if (qi.step()) p.nextId = std::max(p.nextId, std::stoi(qi.s(0)));

    for (auto& s : p.assets) s.recompute();
    *this = std::move(p);
    return true;
}

// rewrites the whole portfolio in one transaction (the data set is small);
// the price_history table is left alone
bool Portfolio::save(const std::string& path) const {
    Db db(path, true);
    if (!db.ok() || !db.exec("BEGIN IMMEDIATE")) return false;
    bool ok = db.exec(
        "DELETE FROM movements; DELETE FROM trades; DELETE FROM accounts;"
        "DELETE FROM assets; DELETE FROM snapshots;");
    {
        Stmt ia(db, "INSERT INTO accounts(id,pos,name,type,initial,rate,since) "
                    "VALUES(?,?,?,?,?,?,?)");
        Stmt im(db, "INSERT INTO movements(account_id,pos,date,descr,amount) VALUES(?,?,?,?,?)");
        Stmt is(db,
                "INSERT INTO assets(id,pos,name,type,units,avg_price,price,isin,url,"
                "equity_pct,long_fixed_pct,short_fixed_pct,commodity_pct,other_pct,price_date)"
                " VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)");
        Stmt it(db, "INSERT INTO trades(asset_id,pos,date,units,price) VALUES(?,?,?,?,?)");
        Stmt in(db, "INSERT OR REPLACE INTO snapshots(date,cash,bank,deposits,stocks,funds,"
                    "etfs) VALUES(?,?,?,?,?,?,?)");
        Stmt iid(db, "INSERT OR REPLACE INTO meta(key,value) VALUES('next_id',?)");
        ok = ok && ia.ok() && im.ok() && is.ok() && it.ok() && in.ok() && iid.ok();

        for (size_t k = 0; ok && k < accounts.size(); k++) {
            const Account& a = accounts[k];
            ok = ia.bind(1, a.id).bind(2, (int)k).bind(3, a.name).bind(4, (int)a.type)
                     .bind(5, a.initial).bind(6, a.rate).bind(7, a.since).run();
            for (size_t j = 0; ok && j < a.txs.size(); j++) {
                const Transaction& t = a.txs[j];
                ok = im.bind(1, a.id).bind(2, (int)j).bind(3, t.date).bind(4, t.desc)
                         .bind(5, t.amount).run();
            }
        }
        for (size_t k = 0; ok && k < assets.size(); k++) {
            const Asset& s = assets[k];
            ok = is.bind(1, s.id).bind(2, (int)k).bind(3, s.name).bind(4, (int)s.type)
                     .bind(5, s.units).bind(6, s.avgPrice).bind(7, s.price).bind(8, s.isin)
                     .bind(9, s.url).bind(10, s.equityPct).bind(11, s.longFixedPct)
                     .bind(12, s.shortFixedPct).bind(13, s.commodityPct)
                     .bind(14, s.otherPct).bind(15, s.priceDate).run();
            for (size_t j = 0; ok && j < s.txs.size(); j++) {
                const AssetTx& t = s.txs[j];
                ok = it.bind(1, s.id).bind(2, (int)j).bind(3, t.date).bind(4, t.units)
                         .bind(5, t.price).run();
            }
        }
        for (size_t k = 0; ok && k < snapshots.size(); k++) {
            const Snapshot& s = snapshots[k];
            ok = in.bind(1, s.date).bind(2, s.cash).bind(3, s.bank).bind(4, s.deposits)
                     .bind(5, s.stocks).bind(6, s.funds).bind(7, s.etfs).run();
        }
        ok = ok && iid.bind(1, std::to_string(nextId)).run();
    }
    if (!ok) {
        db.exec("ROLLBACK");
        return false;
    }
    return db.exec("COMMIT");
}

// ---- price history -----------------------------------------------------------

std::string historyKey(const std::string& isin) {
    std::string out;
    for (char c : isin)
        if (std::isalnum((unsigned char)c)) out += c;
    return out;
}

bool hasPriceHistory(const std::string& dbPath, const std::string& key) {
    Db db(dbPath, false);
    if (!db.ok()) return false;
    Stmt q(db, "SELECT 1 FROM price_history WHERE key=? LIMIT 1");
    return q.ok() && q.bind(1, key).step();
}

bool loadPriceHistory(const std::string& dbPath, const std::string& key, PriceSeries& out) {
    out.clear();
    Db db(dbPath, false);
    if (!db.ok()) return false;
    Stmt q(db, "SELECT date,price FROM price_history WHERE key=? ORDER BY date");
    if (!q.ok()) return false;
    q.bind(1, key);
    while (q.step()) out.emplace_back(q.s(0), q.d(1));
    return true;
}

static bool writeSeries(Db& db, const std::string& key, const PriceSeries& series,
                        bool replace) {
    if (!db.ok() || !db.exec("BEGIN IMMEDIATE")) return false;
    bool ok = true;
    if (replace) {
        Stmt del(db, "DELETE FROM price_history WHERE key=?");
        ok = del.ok() && del.bind(1, key).run();
    }
    Stmt ins(db, "INSERT OR REPLACE INTO price_history(key,date,price) VALUES(?,?,?)");
    ok = ok && ins.ok();
    for (size_t k = 0; ok && k < series.size(); k++)
        ok = ins.bind(1, key).bind(2, series[k].first).bind(3, series[k].second).run();
    if (!ok) {
        db.exec("ROLLBACK");
        return false;
    }
    return db.exec("COMMIT");
}

bool replacePriceHistory(const std::string& dbPath, const std::string& key,
                         const PriceSeries& series) {
    Db db(dbPath, true);
    return writeSeries(db, key, series, true);
}

bool addPricePoint(const std::string& dbPath, const std::string& key,
                   const std::string& date, double price) {
    Db db(dbPath, true);
    if (!db.ok()) return false;
    Stmt ins(db, "INSERT OR IGNORE INTO price_history(key,date,price) VALUES(?,?,?)");
    return ins.ok() && ins.bind(1, key).bind(2, date).bind(3, price).run();
}

// ---- migration from the old text files ---------------------------------------

bool migrateLegacyFiles(const std::string& dbPath, const std::string& legacyDat,
                        std::string* summary) {
    std::error_code ec;
    if (fs::exists(dbPath, ec) || !fs::exists(legacyDat, ec)) return false;
    Portfolio pf;
    if (!pf.loadLegacyText(legacyDat) || !pf.save(dbPath)) {
        fs::remove(dbPath, ec);  // don't leave a half-made db that blocks a retry
        return false;
    }
    // every <KEY>.dat next to it whose stem is a valid history key (so
    // msmoney.dat itself and copies like "msmoney (Copy).dat" are skipped)
    fs::path dir = fs::path(legacyDat).parent_path();
    if (dir.empty()) dir = ".";
    int histories = 0;
    Db db(dbPath, true);
    for (const auto& e : fs::directory_iterator(dir, ec)) {
        if (!e.is_regular_file() || e.path().extension() != ".dat") continue;
        std::string key = e.path().stem().string();
        if (key.empty() || key == "msmoney" || historyKey(key) != key) continue;
        PriceSeries series;
        std::ifstream f(e.path());
        std::string line;
        while (std::getline(f, line)) {
            size_t bar = line.find('|');
            if (bar == std::string::npos) continue;
            try {
                series.emplace_back(line.substr(0, bar), std::stod(line.substr(bar + 1)));
            } catch (...) {
            }
        }
        if (!series.empty() && writeSeries(db, key, series, true)) histories++;
    }
    if (summary)
        *summary = "Imported " + legacyDat + " and " + std::to_string(histories) +
                   " price histor" + (histories == 1 ? "y" : "ies") + " into " + dbPath;
    return true;
}
