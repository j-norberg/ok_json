// Regression tests for the writer:
//   g++ -std=c++11 -g -fsanitize=address,undefined -Isrc src/ok_json_writer.cpp tests/writer_test.cpp -o writer_test
//   ./writer_test

#include "ok_json_writer.h"

#include <clocale>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <string>
#include <type_traits>
#include <utility>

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

static std::string get_json(const Writer& w)
{
	return std::string(w._dest.begin(), w._dest.end());
}

static void check(bool ok, const char* what)
{
	if (!ok)
	{
		++g_failures;
		printf("FAILED: %s\n", what);
	}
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

static void test_null()
{
	const char* no_text = nullptr;
	check_equal(write_value(no_text), "null");

	Writer w;
	{
		Proxy o(w, e_object);
		check(o.add(nullptr, "a"), "null in object");
		check(o.add(no_text, "b"), "null string in object");
		check(o.add("", "c"), "empty string is not null");
		Proxy a(w, e_array, "d");
		check(a.add(nullptr) && a.add(1) && a.add(nullptr), "null in array");
	}
	check_equal(get_json(w), "{\"a\":null,\"b\":null,\"c\":\"\",\"d\":[null,1,null]}");
	check(!w.has_error(), "null is not an error");

	// still needs a key in an object
	Writer w2;
	{
		Proxy o(w2, e_object);
		check(!o.add(nullptr), "null without key");
	}
	check_equal(get_json(w2), "{}");
	check(w2.has_error(), "null without key sets error");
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

static void test_integers()
{
	check_equal(write_value(std::numeric_limits<int>::min()), "-2147483648");
	check_equal(write_value(std::numeric_limits<int32_t>::max()), "2147483647");
	check_equal(write_value(std::numeric_limits<uint32_t>::max()), "4294967295");
	check_equal(write_value(std::numeric_limits<int64_t>::min()), "-9223372036854775808");
	check_equal(write_value(std::numeric_limits<int64_t>::max()), "9223372036854775807");
	check_equal(write_value(std::numeric_limits<uint64_t>::max()), "18446744073709551615");
	check_equal(write_value((int64_t)9007199254740993), "9007199254740993"); // not exact as double

	// every number of digits
	uint64_t power = 1;
	for (int digits = 1; digits <= 20; ++digits)
	{
		check_equal(write_value(power), std::to_string(power));
		check_equal(write_value(power - 1), std::to_string(power - 1));
		check_equal(write_value(-(int64_t)(power / 10)), std::to_string(-(int64_t)(power / 10)));
		power *= digits < 20 ? 10 : 1;
	}

	// these are different types on different platforms
	check_equal(write_value(-1L), "-1");
	check_equal(write_value(1UL), "1");
	check_equal(write_value(-1LL), "-1");
	check_equal(write_value(1ULL), "1");
	check_equal(write_value((size_t)123), "123");

	// small types are converted to int
	check_equal(write_value((short)-7), "-7");
	check_equal(write_value((uint8_t)255), "255");

	// not mixed up with the other types
	check_equal(write_value(0), "0");
	check_equal(write_value(false), "false");
	check_equal(write_value(1.0f), "1");

	Writer w;
	{
		Proxy o(w, e_object);
		check(o.add((int64_t)-5, "a") && o.add((size_t)6, "b"), "integers with key");
		check(!o.add((int64_t)7), "integer without key");
	}
	check_equal(get_json(w), "{\"a\":-5,\"b\":6}");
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

static void test_correct_use()
{
	Writer w;
	check_equal(get_json(w), "");
	{
		Proxy root(w, e_object);
		check(root.add(1, "a"), "add to object");
		{
			Proxy list(w, e_array, "b");
			check(list.add(true) && list.add("x") && list.add(std::string("y")) && list.add(2.5), "add to array");
			Proxy inner(w, e_object);
			check(inner.add(2, "c"), "add to inner object");
		}
		check(root.add(3, "d"), "add after inner container is closed");
	}
	check_equal(get_json(w), "{\"a\":1,\"b\":[true,\"x\",\"y\",2.5,{\"c\":2}],\"d\":3}");
	check(!w.has_error(), "correct use has no error");

	// one json per line, and reusing the memory
	w._dest.push_back('\n');
	{
		Proxy a(w, e_array);
	}
	check_equal(get_json(w).substr(get_json(w).find('\n')), "\n[]");
	w._dest.clear();
	{
		Proxy a(w, e_array);
	}
	check_equal(get_json(w), "[]");
	check(!w.has_error(), "several documents");
}

static void test_wrong_key()
{
	Writer w;
	{
		Proxy o(w, e_object);
		check(!o.add(1), "no key in object");
		check(w.has_error(), "no key in object sets error");
		check(!o.add("x") && !o.add(std::string("x")) && !o.add(1.5) && !o.add(true), "no key in object, all types");
		check(o.add(2, "a"), "works after an error");
		{
			Proxy skipped(w, e_array);
			check(!skipped.add(3), "add to skipped container");
		}
		Proxy a(w, e_array, "b");
		check(!a.add(4, "c"), "key in array");
		check(a.add(5), "works after an error in array");
		Proxy also_skipped(w, e_object, "d");
	}
	check_equal(get_json(w), "{\"a\":2,\"b\":[5]}");

	Writer root_key;
	{
		Proxy o(root_key, e_object, "a");
	}
	check_equal(get_json(root_key), "");
	check(root_key.has_error(), "key on outermost");
}

static void test_wrong_order()
{
	Writer w;
	{
		Proxy a(w, e_array);
		{
			Proxy b(w, e_array);
			check(!a.add(1), "inner container is open");
			check(b.add(2), "inner container");
		}
		check(a.add(3), "inner container is closed");
	}
	check_equal(get_json(w), "[[2],3]");
	check(w.has_error(), "wrong order sets error");

	// outer is destroyed first
	Writer w2;
	Proxy* outer = new Proxy(w2, e_object);
	Proxy* inner = new Proxy(w2, e_array, "a");
	inner->add(1);
	delete outer;
	check(!inner->add(2), "already closed");
	delete inner;
	check_equal(get_json(w2), "{\"a\":[1]}");
	check(w2.has_error(), "outer destroyed first sets error");

	// two documents without anything between them
	Writer w3;
	{
		Proxy a(w3, e_array);
	}
	{
		Proxy a(w3, e_array);
	}
	check_equal(get_json(w3), "[]");
	check(w3.has_error(), "second outermost sets error");
}

static Proxy make_array(Writer& w, const char* key = nullptr)
{
	return Proxy(w, e_array, key);
}

static Proxy make_array_with_value(Writer& w)
{
	Proxy a(w, e_array);
	a.add(0);
	return a;
}

// also try this with -fno-elide-constructors, otherwise the compiler can avoid most of the moves
static void test_move()
{
	static_assert(!std::is_copy_constructible<Proxy>::value && !std::is_copy_assignable<Proxy>::value, "a copy would not be able to add anything");

	Writer w;
	{
		Proxy a = make_array(w);
		check(a.add(1), "add after return");
	}
	check_equal(get_json(w), "[1]");

	Writer w2;
	{
		Proxy a = make_array_with_value(w2);
		check(a.add(1), "add before and after return");
	}
	check_equal(get_json(w2), "[0,1]");

	Writer w3;
	{
		Proxy a = make_array(w3);
	}
	check_equal(get_json(w3), "[]");

	Writer w4;
	{
		Proxy o(w4, e_object);
		{
			Proxy a = make_array(w4, "a");
			check(a.add(1), "add to nested after return");
		}
		check(o.add(2, "b"), "add to outer after nested");

		// moving the outer one while an inner one is open
		Proxy inner(w4, e_array, "c");
		Proxy moved = std::move(o);
		check(inner.add(3), "add to inner after outer is moved");
	}
	check_equal(get_json(w4), "{\"a\":[1],\"b\":2,\"c\":[3]}");
	check(!w.has_error() && !w2.has_error() && !w3.has_error(), "move is not an error");

	Writer w5;
	{
		Proxy a(w5, e_array);
		Proxy b = std::move(a);
		check(!a.add(1), "add to the old one");
		check(b.add(2), "add to the new one");
	}
	check_equal(get_json(w5), "[2]");
	check(w5.has_error(), "add to the old one sets error");
}

int main()
{
	test_move();
	test_correct_use();
	test_wrong_key();
	test_wrong_order();
	test_strings();
	test_null();
	test_numbers();
	test_integers();
	test_locale();

	if (g_failures == 0)
		puts("all tests passed");
	return g_failures == 0 ? 0 : 1;
}
