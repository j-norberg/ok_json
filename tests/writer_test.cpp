// Regression tests for the writer:
//   g++ -std=c++17 -g -fsanitize=address,undefined -Isrc src/ok_json_writer.cpp tests/writer_test.cpp -o writer_test
//   ./writer_test

#include "ok_json_writer.h"

#include <clocale>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <string>

using namespace OkJsonWriter;

static int g_failures = 0;

static void check_equal(const std::string& got, const std::string& expected)
{
	if (got != expected)
	{
		++g_failures;
		printf("FAILED: got %s expected %s\n", got.c_str(), expected.c_str());
	}
}

// text without the comment on the first line
static std::string get_json(const Writer& w)
{
	std::string s(w._dest.begin(), w._dest.end());
	return s.substr(s.find('\n') + 1);
}

template <typename T>
static std::string write_value(const T& value)
{
	Writer w;
	{
		Proxy a(w, e_array);
		a.add(value);
	}
	std::string s = get_json(w);
	return s.substr(1, s.size() - 2); // remove [ and ]
}

static void test_strings()
{
	check_equal(write_value("plain"), "\"plain\"");
	check_equal(write_value(""), "\"\"");
	check_equal(write_value("say \"hi\""), "\"say \\\"hi\\\"\"");
	check_equal(write_value("C:\\"), "\"C:\\\\\"");
	check_equal(write_value("\b\f\n\r\t"), "\"\\b\\f\\n\\r\\t\"");
	check_equal(write_value("\x01\x1f\x7f"), "\"\\u0001\\u001f\x7f\"");
	check_equal(write_value("\xc3\xa5"), "\"\xc3\xa5\"");
	check_equal(write_value(std::string("a\0b", 3)), "\"a\\u0000b\"");

	Writer w;
	{
		Proxy o(w, e_object);
		o.add("x\",\"admin\":\"1", "k\"1");
		Proxy child(w, e_object, "k\\2");
	}
	check_equal(get_json(w), "{\"k\\\"1\":\"x\\\",\\\"admin\\\":\\\"1\",\"k\\\\2\":{}}");
}

static void test_numbers()
{
	check_equal(write_value(0.0), "0");
	check_equal(write_value(5.0), "5");
	check_equal(write_value(0.1), "0.1");
	check_equal(write_value(-2.5), "-2.5");
	check_equal(write_value(1e-7), "1e-07");
	check_equal(write_value(1e100), "1e+100");
	check_equal(write_value(0.1 + 0.2), "0.30000000000000004");
	check_equal(write_value(42), "42");

	typedef std::numeric_limits<double> limits;
	check_equal(write_value(limits::quiet_NaN()), "null");
	check_equal(write_value(limits::infinity()), "null");
	check_equal(write_value(-limits::infinity()), "null");

	const double values[] = { 1.0 / 3.0, 3.141592653589793, 123456789.123456789, limits::max(), limits::min(), limits::denorm_min(), -limits::max() };
	for (double v : values)
	{
		std::string s = write_value(v);
		if (strtod(s.c_str(), nullptr) != v)
			check_equal(s, "the same double");
	}
}

static void test_locale()
{
	// only tested if a locale with decimal comma is installed
	if (setlocale(LC_NUMERIC, "de_DE.UTF-8") == nullptr && setlocale(LC_NUMERIC, "sv_SE.UTF-8") == nullptr)
	{
		puts("skipped locale test");
		return;
	}
	check_equal(write_value(2.5), "2.5");
	setlocale(LC_NUMERIC, "C");
}

int main()
{
	test_strings();
	test_numbers();
	test_locale();

	if (g_failures == 0)
		puts("all tests passed");
	return g_failures == 0 ? 0 : 1;
}
