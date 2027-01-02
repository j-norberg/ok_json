// Tests the difference between a missing value and null:
//   g++ -std=c++17 -g -fsanitize=address,undefined -Isrc src/ok_json_reader.cpp tests/reader_exists_test.cpp -o reader_exists_test
//   ./reader_exists_test

#include "ok_json_reader.h"

#include <cstdio>
#include <string>

using namespace OkJsonReader;

static int g_failures = 0;

static void check(bool ok, const char* what)
{
	if (!ok)
	{
		++g_failures;
		printf("FAILED: %s\n", what);
	}
}

static void check_proxy(const Proxy& p, bool exists, bool is_null, const char* what)
{
	check(p.exists() == exists && p.is_null() == is_null, what);
	check((p.get_type() == e_missing) == !exists && (p.get_type() == e_null) == is_null, what);

	// nothing can be read from a missing value
	if (!exists)
	{
		TextSpan span;
		std::string text;
		double number;
		bool boolean;
		check(!p.try_get(span) && !p.try_get(text) && !p.try_get(number) && !p.try_get(boolean) && !p.try_get_number_text(span), what);
		check(p.size() == 0 && p.get_key(0)._b == nullptr, what);

		// this should be a description, and not point into the text
		TextSpan raw = p.debug_get_as_raw_string();
		check(std::string(raw._b, raw._e) == "missing value can not be viewed as string", what);
	}
}

int main()
{
	Reader reader;
	check_proxy(reader.get_root(), false, false, "before parse");

	std::string error;
	check(reader.parse("{\"null\":null,\"zero\":0,\"empty\":\"\",\"false\":false,\"object\":{},\"array\":[],\"nested\":{\"a\":[null,1]}}", -1, &error), "parse");
	Proxy root = reader.get_root();
	check_proxy(root, true, false, "root");
	check_proxy(root.get_child("null"), true, true, "null");
	check_proxy(root.get_child("missing"), false, false, "missing");
	check_proxy(root.get_child(HashedKeyStripped::from_string("null")), true, true, "null, stripped key");
	check_proxy(root.get_child(HashedKeyStripped::from_string("missing")), false, false, "missing, stripped key");

	// these are not null
	const char* keys[] = { "zero", "empty", "false", "object", "array", "nested" };
	for (const char* key : keys)
		check_proxy(root.get_child(key), true, false, key);

	// by index, and in several steps
	check_proxy(root.get_child(0), true, true, "first is null");
	check_proxy(root.get_child(-1), false, false, "index -1");
	check_proxy(root.get_child(7), false, false, "index after the last");
	check_proxy(root.get_child("nested").get_child("a").get_child(0), true, true, "nested null");
	check_proxy(root.get_child("nested").get_child("a").get_child(2), false, false, "nested out of range");
	check_proxy(root.get_child("missing").get_child("a").get_child(0), false, false, "inside of missing");
	check_proxy(root.get_child("zero").get_child("a"), false, false, "key in a number");
	check_proxy(root.get_child("null").get_child("a"), false, false, "key in null");

	// the first and only thing in the text
	check(reader.parse("null", -1, &error), "parse null");
	check_proxy(reader.get_root(), true, true, "null as root");
	check(reader.parse("{}", -1, &error), "parse empty object");
	check_proxy(reader.get_root(), true, false, "empty object as root");

	// nothing is left after an error, with or without a place for the description
	check(!reader.parse("{\"a\":1} x", -1, &error) && !error.empty(), "error after the root");
	check_proxy(reader.get_root(), false, false, "after an error");
	check(reader.parse("[1]"), "parse again");
	check(!reader.parse("[1"), "error without description");
	check_proxy(reader.get_root(), false, false, "after an error without description");

	if (g_failures == 0)
		puts("all tests passed");
	return g_failures == 0 ? 0 : 1;
}
