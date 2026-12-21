#define DUCKDB_EXTENSION_MAIN

#include "unirate_extension.hpp"
#include "duckdb.hpp"
#include "duckdb/common/exception.hpp"
#include "duckdb/function/scalar_function.hpp"
#include "duckdb/common/vector_operations/unary_executor.hpp"
#include "duckdb/common/vector_operations/binary_executor.hpp"
#include "duckdb/common/vector_operations/ternary_executor.hpp"
#include "duckdb/common/optional.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <string>

namespace duckdb {

namespace {

// Decimal places used when formatting each currency (Unicode CLDR). Codes not
// listed use 2.
struct MinorUnits {
	const char *code;
	int32_t digits;
};

const MinorUnits MINOR_UNITS[] = {
    {"AFN", 0}, {"ALL", 0}, {"BHD", 3}, {"BIF", 0}, {"CLP", 0}, {"COP", 0}, {"DJF", 0}, {"GNF", 0},
    {"HUF", 0}, {"IDR", 0}, {"IQD", 0}, {"IRR", 0}, {"ISK", 0}, {"JOD", 3}, {"JPY", 0}, {"KMF", 0},
    {"KPW", 0}, {"KRW", 0}, {"KWD", 3}, {"LAK", 0}, {"LBP", 0}, {"LYD", 3}, {"MGA", 0}, {"MMK", 0},
    {"OMR", 3}, {"PKR", 0}, {"PYG", 0}, {"RWF", 0}, {"SLL", 0}, {"SOS", 0}, {"SYP", 0}, {"TND", 3},
    {"UGX", 0}, {"VND", 0}, {"VUV", 0}, {"XAF", 0}, {"XOF", 0}, {"XPF", 0}, {"YER", 0},
};

// Standard VAT rates in percent (UniRate API snapshot of 2026-01-22). EL is
// Greece, XI is Northern Ireland.
struct VatRate {
	const char *country;
	double rate;
};

const VatRate VAT_RATES[] = {
    {"AT", 20}, {"BE", 21}, {"BG", 20},   {"CY", 19}, {"CZ", 21}, {"DE", 19}, {"DK", 25}, {"EE", 24},
    {"EL", 24}, {"ES", 21}, {"FI", 25.5}, {"FR", 20}, {"HR", 25}, {"HU", 27}, {"IE", 23}, {"IT", 22},
    {"LT", 21}, {"LU", 17}, {"LV", 21},   {"MT", 18}, {"NL", 21}, {"PL", 23}, {"PT", 23}, {"RO", 21},
    {"SE", 25}, {"SI", 22}, {"SK", 23},   {"UK", 20}, {"XI", 20},
};

std::string Upper(const string_t &input) {
	std::string s = input.GetString();
	std::string out;
	out.reserve(s.size());
	for (char c : s) {
		if (!std::isspace(static_cast<unsigned char>(c))) {
			out.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
		}
	}
	return out;
}

int32_t Digits(const std::string &code) {
	for (const auto &m : MINOR_UNITS) {
		if (code == m.code) {
			return m.digits;
		}
	}
	return 2;
}

bool ValidCode(const std::string &code) {
	if (code.size() < 2 || code.size() > 10) {
		return false;
	}
	for (char c : code) {
		if (!std::isalnum(static_cast<unsigned char>(c))) {
			return false;
		}
	}
	return true;
}

double RoundTo(double amount, int32_t digits) {
	double scale = std::pow(10.0, digits);
	// round half away from zero, after removing binary noise such as 2.675 -> 2.67499999
	double scaled = amount * scale;
	double nudged = scaled + (scaled >= 0 ? 1e-9 : -1e-9) * std::max(1.0, std::fabs(scaled));
	return std::round(nudged) / scale;
}

std::string UrlEncode(const std::string &s) {
	static const char *hex = "0123456789ABCDEF";
	std::string out;
	for (unsigned char c : s) {
		if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
			out.push_back(static_cast<char>(c));
		} else {
			out.push_back('%');
			out.push_back(hex[c >> 4]);
			out.push_back(hex[c & 15]);
		}
	}
	return out;
}

void MinorUnitsFun(DataChunk &args, ExpressionState &state, Vector &result) {
	UnaryExecutor::Execute<string_t, int32_t>(args.data[0], result, args.size(),
	                                          [&](string_t code) { return Digits(Upper(code)); });
}

void RoundMoneyFun(DataChunk &args, ExpressionState &state, Vector &result) {
	BinaryExecutor::Execute<double, string_t, double>(
	    args.data[0], args.data[1], result, args.size(),
	    [&](double amount, string_t code) { return RoundTo(amount, Digits(Upper(code))); });
}

void ConvertFun(DataChunk &args, ExpressionState &state, Vector &result) {
	TernaryExecutor::Execute<double, double, string_t, double>(
	    args.data[0], args.data[1], args.data[2], result, args.size(),
	    [&](double amount, double rate, string_t to) { return RoundTo(amount * rate, Digits(Upper(to))); });
}

void VatRateFun(DataChunk &args, ExpressionState &state, Vector &result) {
	UnaryExecutor::Execute<string_t, double>(args.data[0], result, args.size(),
	                                         [&](string_t country) -> optional<double> {
		                                         std::string c = Upper(country);
		                                         if (c == "GR") {
			                                         c = "EL";
		                                         } else if (c == "GB") {
			                                         c = "UK";
		                                         }
		                                         for (const auto &v : VAT_RATES) {
			                                         if (c == v.country) {
				                                         return v.rate;
			                                         }
		                                         }
		                                         return nullopt;
	                                         });
}

void RatesUrlFun(DataChunk &args, ExpressionState &state, Vector &result) {
	BinaryExecutor::Execute<string_t, string_t, string_t>(
	    args.data[0], args.data[1], result, args.size(), [&](string_t base, string_t key) {
		    std::string b = Upper(base);
		    if (!ValidCode(b)) {
			    throw InvalidInputException("unirate_rates_url: invalid currency code '%s'", base.GetString());
		    }
		    std::string url =
		        "https://api.unirateapi.com/api/rates?from=" + b + "&format=csv&api_key=" + UrlEncode(key.GetString());
		    return StringVector::AddString(result, url);
	    });
}

} // namespace

static void LoadInternal(ExtensionLoader &loader) {
	loader.RegisterFunction(
	    ScalarFunction("unirate_minor_units", {LogicalType::VARCHAR}, LogicalType::INTEGER, MinorUnitsFun));
	loader.RegisterFunction(ScalarFunction("unirate_round_money", {LogicalType::DOUBLE, LogicalType::VARCHAR},
	                                       LogicalType::DOUBLE, RoundMoneyFun));
	loader.RegisterFunction(ScalarFunction("unirate_convert",
	                                       {LogicalType::DOUBLE, LogicalType::DOUBLE, LogicalType::VARCHAR},
	                                       LogicalType::DOUBLE, ConvertFun));
	loader.RegisterFunction(
	    ScalarFunction("unirate_vat_rate", {LogicalType::VARCHAR}, LogicalType::DOUBLE, VatRateFun));
	auto rates_url = ScalarFunction("unirate_rates_url", {LogicalType::VARCHAR, LogicalType::VARCHAR},
	                                LogicalType::VARCHAR, RatesUrlFun);
	rates_url.SetFallible(); // throws on an invalid currency code
	loader.RegisterFunction(rates_url);
}

void UnirateExtension::Load(ExtensionLoader &loader) {
	LoadInternal(loader);
}
std::string UnirateExtension::Name() {
	return "unirate";
}

std::string UnirateExtension::Version() const {
#ifdef EXT_VERSION_UNIRATE
	return EXT_VERSION_UNIRATE;
#else
	return "";
#endif
}

} // namespace duckdb

extern "C" {

DUCKDB_CPP_EXTENSION_ENTRY(unirate, loader) {
	duckdb::LoadInternal(loader);
}
}
