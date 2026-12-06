# msmoney

A small Microsoft Money-style personal finance manager written in C++17 with
SDL3 and Dear ImGui (vendored in `src/vendor/imgui`, using the SDL3 +
SDL_Renderer backends), with data kept in SQLite (amalgamation vendored in
`src/vendor/sqlite`). Text uses the system DejaVu fonts when available,
falling back to ImGui's built-in font.

![msmoney — Global Position view](assets/Screen.png)

## Features

- **Global Position** — net worth at a glance: cash, bank accounts, deposits
  and investments with subtotals, plus an asset-allocation bar. Deposits show
  their interest rate and an "Accrued interest (unpaid)" line computed daily
  (simple interest, ACT/365) that counts toward the subtotal and net worth.
- **Movements** — per-account transaction register with running balance,
  add movements (income/expense) and delete them (red *x* per row, with
  confirmation), create new accounts (Cash / Bank / Deposit).
  Deposits have no movement register: selecting one shows a detail card with
  principal, rate, accrual start and accrued interest, plus an *Edit terms*
  button. When the bank actually pays the interest, record it as a movement
  on a bank account and move the deposit's accrual date forward.
- **Investments** — stocks and funds with a full trade history: every Buy/Sell
  is stored with its date, units and execution price. Units, average cost
  (average-cost method), realized P/L and unrealized gain are all computed
  from that history; selecting an asset shows its movements and per-sale
  realized P/L. No cash account is involved and the execution price does not
  touch the market price; the current price/NAV is set with *Update price*.
- **Timeline** — net-worth history built from snapshots. The global *Snapshot*
  button (top right, available from any tab) stores today's position — cash,
  bank, deposits (incl. accrued interest), stocks and funds — one snapshot per
  day, re-snapshotting the same day overwrites it. The tab charts every
  category plus the total over time (hover for exact figures) and lists all
  snapshots below, where they can be deleted.
- Accounts (including deposits) and assets can be deleted with their red
  *Delete* button; a confirmation dialog always asks first.
- Data is saved automatically to a single SQLite database, `msmoney.db`, in
  the working directory or in the folder set by `data_root` in `config.ini`
  (see *Configuration*). It holds the portfolio and the cached daily price
  histories of Finect-priced assets. Delete the file to start over with
  sample data.

## Build

```sh
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
./build/msmoney
```

Unit tests for the model layer (no SDL/ImGui needed):

```sh
ctest --test-dir build --output-on-failure
```

## Configuration

An optional `config.ini` in the working directory sets the folder where
`msmoney.db` is kept (e.g. a synced folder). `data_root` is a directory, not
a file: the database is always named `msmoney.db` inside it, and the folder
must already exist. Lines starting with `#` or `;` are comments; `~/` expands
to `$HOME` (or `%USERPROFILE%` on Windows when `HOME` is unset):

```ini
# folder holding msmoney.db (default: the working directory)
data_root = ~/Documents
```

On Windows, both `C:\tools\position` and `C:/tools/position` work.

## Controls

- `1` / `2` / `3` / `4` or the top tabs: switch view
- Click an account or asset row to select it
- Mouse wheel: scroll the movement list
- In dialogs: `Tab` next field, `Enter` accept, `Esc` cancel.
  Decimal comma or point are both accepted in numbers.

## Data file

`msmoney.db` is a plain SQLite 3 database (`sqlite3 msmoney.db .schema`):

```
accounts(id, pos, name, type, initial, rate, since)   type: 0 cash, 1 bank, 2 deposit
movements(account_id, pos, date, descr, amount)
assets(id, pos, name, type, units, avg_price, price, isin, url,
       equity_pct, long_fixed_pct, short_fixed_pct, commodity_pct, other_pct,
       price_date)                                     type: 0 stock, 1 fund, 2 ETF
trades(asset_id, pos, date, units, price)              units > 0 buy, < 0 sell
snapshots(date, cash, bank, deposits, stocks, funds, etfs)   one per day
price_history(key, date, price)                        key: the ISIN, alphanumerics only
meta(key, value)                                       schema_version, next_id
```

Each save rewrites the portfolio tables in one transaction; the default
rollback journal is used, so at rest the data is exactly one file.

**Upgrading from the text format:** on start-up, if `msmoney.db` doesn't exist
but an old `msmoney.dat` does in the same folder, it is imported together with
every `<ISIN>.dat` price-history file next to it. The old files are left in
place and can be deleted once you're happy with the result.
