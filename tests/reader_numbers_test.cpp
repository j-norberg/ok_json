// Tests for long and large numbers in the reader:
//   g++ -std=c++17 -g -fsanitize=address,undefined -Isrc src/ok_json_reader.cpp tests/reader_numbers_test.cpp -o reader_numbers_test
//   ./reader_numbers_test

#include "ok_json_reader.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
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

template <typename T>
static void check_integer(const char* text, bool fits, T expected = 0)
{
	Reader reader;
	std::string error;
	T v = 123;
	check(reader.parse(text, -1, &error), text);
	check(reader.get_root().try_get(v) == fits, text);
	check(v == (fits ? expected : 123), text);
}

static void test_how_it_is_written()
{
	const char* text = "[1,1.0,1e3,-1.5E-3,\"1.0e1\",true,123456789012345678901234567890]";
	const bool fraction[] = { false, true, false, true, false, false, false };
	const bool exponent[] = { false, false, true, true, false, false, false };
	const char* written[] = { "1", "1.0", "1e3", "-1.5E-3", nullptr, nullptr, "123456789012345678901234567890" };

	Reader reader;
	std::string error;
	check(reader.parse(text, -1, &error), text);
	for (int i = 0; i < 7; ++i)
	{
		Proxy p = reader.get_root().get_child(i);
		check(p.has_fraction() == fraction[i] && p.has_exponent() == exponent[i], "flags");

		TextSpan span;
		int v;
		double d;
		bool is_number = written[i] != nullptr;
		check(p.try_get_number_text(span) == is_number, "number text");
		if (is_number)
			check(std::string(span._b, span._e) == written[i] && p.try_get(d), written[i]);
		else
			check(!p.try_get(v) && !p.try_get(d), "not a number");
	}
}

int main()
{
	// all the parts that a number can have
	check_double("0", e_int);
	check_double("-0", e_int);
	check_double("0.5", e_number);
	check_double("-10.25", e_number);
	check_double("0e0", e_number);
	check_double("1e5", e_number);
	check_double("1E+5", e_number);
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
	check_double("12345678901234567890e5", e_number);
	check_double("12345678901234567890e-5", e_number);
	check_double("0." + ones, e_number);
	check_double("3." + ones, e_number);
	check_double("0." + zeros, e_number);

	check_int("2147483647", true, 2147483647);
	check_int("-2147483648", true, -2147483647 - 1);
	check_int("2147483648", false);
	check_int("-2147483649", false);
	check_int("3000000000", false);
	check_int("12345678901234567890", false);
	check_int("1e400", false);
	check_int("2147483647.5", false);
	check_int("-2.5", false);

	// whole numbers, no matter how they are written
	check_int("-0", true, 0);
	check_int("0.000", true, 0);
	check_int("0e-5", true, 0);
	check_int("2.0", true, 2);
	check_int("2e3", true, 2000);
	check_int("-2.5e1", true, -25);
	check_int("2500e-2", true, 25);
	check_int("2500e-3", false);
	check_int("0.002147483647e12", true, 2147483647);
	check_int(("1" + zeros + "e-400").c_str(), true, 1);
	check_int(("0." + zeros + "5e401").c_str(), true, 5);
	check_int("1e99999999999999999999", false);
	check_int("1e-99999999999999999999", false);
	check_int("0e99999999999999999999", true, 0);

	// limits of each type
	check_integer<unsigned int>("4294967295", true, 4294967295u);
	check_integer<unsigned int>("4294967296", false);
	check_integer<unsigned int>("-1", false);
	check_integer<unsigned int>("-0", true, 0);
	check_integer<int64_t>("9223372036854775807", true, std::numeric_limits<int64_t>::max());
	check_integer<int64_t>("9223372036854775808", false);
	check_integer<int64_t>("-9223372036854775808", true, std::numeric_limits<int64_t>::min());
	check_integer<int64_t>("-9223372036854775809", false);
	check_integer<int64_t>("9007199254740993", true, 9007199254740993); // not exact as double
	check_integer<int64_t>("9007199254740993.0", true, 9007199254740993);
	check_integer<uint64_t>("18446744073709551615", true, std::numeric_limits<uint64_t>::max());
	check_integer<uint64_t>("18446744073709551616", false);
	check_integer<uint64_t>("184467440737095516150", false);
	check_integer<long>("-5", true, -5);
	check_integer<unsigned long>("5", true, 5);
	check_integer<long long>("-5", true, -5);
	check_integer<unsigned long long>("5", true, 5);

	test_how_it_is_written();

	if (g_failures == 0)
		puts("all tests passed");
	return g_failures == 0 ? 0 : 1;
}
