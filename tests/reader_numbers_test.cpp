// Tests for long and large numbers in the reader:
//   g++ -std=c++11 -g -fsanitize=address,undefined -Isrc src/ok_json_reader.cpp src/ok_json_writer.cpp tests/reader_numbers_test.cpp -o reader_numbers_test
//   ./reader_numbers_test

#include "ok_json_reader.h"
#include "ok_json_writer.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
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

// should be the nearest double, same as strtod
static void check_double(const std::string& text, Type type)
{
	Reader reader;
	double v = 0;
	check(reader.parse(text.c_str()) && reader.get_root().try_get(v), "parse " + text);

	double expected = strtod(text.c_str(), nullptr);
	check(v == expected && std::signbit(v) == std::signbit(expected), "value " + text);
	check(reader.get_root().get_type() == type, "type " + text);
}

static void check_int(const char* text, bool fits, int expected = 0)
{
	Reader reader;
	int v = 1234;
	check(reader.parse(text), text);
	check(reader.get_root().try_get(v) == fits, text);
	check(v == (fits ? expected : 1234), text); // not changed if it does not fit
}

template <typename T>
static void check_integer(const char* text, bool fits, T expected = 0)
{
	Reader reader;
	T v = 123;
	check(reader.parse(text), text);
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
	check(reader.parse(text), text);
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

// a double should be the same after writing and reading it
static void test_round_trip()
{
	uint64_t bits = 1;
	for (int i = 0; i < 20000; ++i)
	{
		// simple random numbers, used as the bits in a double
		bits ^= bits << 13;
		bits ^= bits >> 7;
		bits ^= bits << 17;
		double value;
		memcpy(&value, &bits, sizeof(value));
		if (!std::isfinite(value))
			continue;

		OkJsonWriter::Writer writer;
		{
			OkJsonWriter::Proxy a(writer, OkJsonWriter::e_array);
			a.add(value);
		}

		Reader reader;
		double v = 0;
		bool ok = reader.parse(writer._dest.data(), (int)writer._dest.size()) && reader.get_root().get_child(0).try_get(v);
		check(ok && v == value, "round trip " + std::string(writer._dest.begin(), writer._dest.end()));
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

	// close to halfway between two doubles
	check_double("9007199254740993", e_int);
	check_double("9007199254740992.9999999999999999", e_number);
	check_double("9007199254740993." + zeros + zeros + "1", e_number);
	check_double("9007199254740993." + zeros + zeros, e_number);
	check_double("0.1", e_number);
	check_double("0.30000000000000004", e_number);
	check_double("-123.456", e_number);
	check_double("8.5e22", e_number);
	check_double("1e23", e_number);
	check_double("7e-23", e_number);
	check_double("0." + zeros + "123e401", e_number);

	// the largest and the smallest
	check_double("1.7976931348623157e308", e_number);
	check_double("1.7976931348623158e308", e_number);
	check_double("1.7976931348623159e308", e_number); // inf
	check_double("2.2250738585072014e-308", e_number);
	check_double("2.2250738585072011e-308", e_number);
	check_double("4.9406564584124654e-324", e_number);
	check_double("2.4703282292062328e-324", e_number);
	check_double("2.4703282292062327e-324", e_number); // 0
	check_double("-1e-400", e_number);
	test_round_trip();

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

	// every number of digits
	uint64_t power = 1;
	for (int digits = 1; digits <= 20; ++digits)
	{
		check_integer<uint64_t>(std::to_string(power).c_str(), true, power);
		check_integer<uint64_t>(std::to_string(power - 1).c_str(), true, power - 1);
		check_integer<int64_t>(("-" + std::to_string(power / 10)).c_str(), true, -(int64_t)(power / 10));
		power *= digits < 20 ? 10 : 1;
	}
	check_integer<uint64_t>("99999999999999999999", false); // 20 digits, but too large
	check_integer<uint64_t>("100000000000000000000", false); // 21 digits

	test_how_it_is_written();

	if (g_failures == 0)
		puts("all tests passed");
	return g_failures == 0 ? 0 : 1;
}
