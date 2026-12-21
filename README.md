# unirate: currency helpers for DuckDB

A DuckDB extension for working with money in more than one currency, plus a helper to load live exchange rates from the [UniRate API](https://unirateapi.com) with DuckDB's own `read_csv`. Pure C++17, no external libraries.

| Function | Result |
|---|---|
| `unirate_minor_units(code)` | Decimal places of a currency (JPY 0, USD 2, KWD 3; CLDR). Unknown codes give 2. |
| `unirate_round_money(amount, code)` | `amount` rounded to the currency's decimals, half away from zero. |
| `unirate_convert(amount, rate, to_code)` | `amount * rate`, rounded to the target currency. |
| `unirate_vat_rate(country)` | Standard VAT rate in percent for EU countries (+ UK, XI), snapshot of 2026-01-22. `GR` and `GB` are accepted. NULL otherwise. |
| `unirate_rates_url(base, api_key)` | URL of the UniRate rates CSV for a base currency, for use with `read_csv`. |

## Install

```sql
INSTALL unirate FROM community;
LOAD unirate;
```

## Load live rates

Get a free API key at [unirateapi.com](https://unirateapi.com), then:

```sql
SET VARIABLE rates_url = unirate_rates_url('USD', getenv('UNIRATE_API_KEY'));
CREATE TABLE rates AS
  SELECT currency, rate FROM read_csv(getvariable('rates_url'));

SELECT o.id, o.amount_usd,
       unirate_convert(o.amount_usd, r.rate, o.currency) AS amount_local
FROM orders o JOIN rates r ON r.currency = o.currency;
```

The CSV has the columns `currency,rate,result`, one row per currency, quoted for one unit of the base currency. `read_csv` over https uses the `httpfs` extension, which DuckDB loads automatically.

## Rounding and VAT

```sql
SELECT unirate_round_money(1234.5678, 'JPY');     -- 1235.0
SELECT unirate_round_money(2.675, 'EUR');         -- 2.68
SELECT round(100 * (1 + unirate_vat_rate('DE') / 100), unirate_minor_units('EUR'));  -- 119.0
```

Amounts are DOUBLE. For accounting, store integer minor units and the rate you used next to each amount.

## Build

Based on the [DuckDB extension template](https://github.com/duckdb/extension-template):

```sh
git clone --recurse-submodules https://github.com/UniRate-API/duckdb-unirate.git
cd duckdb-unirate && make && make test
```

## License

MIT. API documentation: [unirateapi.com/apidocs](https://unirateapi.com/apidocs/).
