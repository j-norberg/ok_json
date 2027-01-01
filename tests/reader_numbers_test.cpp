// Tests for long and large numbers in the reader:
//   g++ -std=c++17 -g -fsanitize=address,undefined -Isrc src/ok_json_reader.cpp tests/reader_numbers_test.cpp -o reader_numbers_test
//   ./reader_numbers_test

#include "ok_json_reader.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>

using namespace OkJsonReader;

static int g_failures = 0;

static void check(bool ok, const std::string& what)
{
	if (!ok)
	{
		++g_failures;
		printf("FAILED: %s\n", what.substr(0, 60).c_str());
	}
}

// compares with strtod, large powers of 10 are not exact so allow for a small difference
static void check_double(const std::string& text, Type type)
{
	Reader reader;
	std::string error;
	double v = 0;
	check(reader.parse(text.c_str(), -1, &error) && reader.get_root().try_get(v), "parse " + text);

	double expected = strtod(text.c_str(), nullptr);
	check(v == expected || std::fabs(v - expected) <= std::fabs(expected) * 1e-15, "value " + text);
	check(reader.get_root().debug_get_type() == type, "type " + text);
}

static void check_int(const char* text, bool fits, int expected = 0)
{
	Reader reader;
	std::string error;
	int v = 1234;
	check(reader.parse(text, -1, &error), text);
	check(reader.get_root().try_get(v) == fits, text);
	check(v == (fits ? expected : 1234), text); // not changed if it does not fit
}

int main()
{
	// all the parts that a number can have
	check_double("0", e_int);
	check_double("-0", e_int);
	check_double("0.5", e_number);
	check_double("-10.25", e_number);
	check_double("0e0", e_int);
	check_double("1e5", e_int);
	check_double("1E+5", e_int);
	check_double("1.5e-5", e_number);
	check_double("-0.1E-10", e_number);

	const std::string zeros(400, '0');
	const std::string ones(400, '1');

	// around the limits of int64
	check_double("9223372036854775807", e_int);
	check_double("9223372036854775808", e_int);
	check_double("-9223372036854775808", e_int);
	check_double("18446744073709551616", e_int);
	check_double("12345678901234567890", e_int);
	check_double("-12345678901234567890", e_int);
	check_double("99999999999999999999999999999999", e_int);

	// hundreds of digits
	check_double("1" + zeros.substr(0, 308), e_int);
	check_double(ones.substr(0, 309), e_int);
	check_double("1" + zeros, e_int); // inf
	check_double("1" + zeros + "e-400", e_number);
	check_double(ones + "e-390", e_number);
	check_double("12345678901234567890.5", e_number);
	check_double("12345678901234567890e5", e_int);
	check_double("12345678901234567890e-5", e_number);
	check_double("0." + ones, e_number);
	check_double("3." + ones, e_number);
	check_double("0." + zeros, e_int);

	check_int("2147483647", true, 2147483647);
	check_int("-2147483648", true, -2147483647 - 1);
	check_int("2147483648", false);
	check_int("-2147483649", false);
	check_int("3000000000", false);
	check_int("12345678901234567890", false);
	check_int("1e400", false);
	check_int("2147483647.5", true, 2147483647);
	check_int("-2.5", true, -2);

	if (g_failures == 0)
		puts("all tests passed");
	return g_failures == 0 ? 0 : 1;
}
