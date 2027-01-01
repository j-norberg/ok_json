// Regression tests for escaped strings and truncated documents:
//   g++ -std=c++17 -g -fsanitize=address,undefined -Isrc src/ok_json_reader.cpp tests/reader_strings_test.cpp -o reader_strings_test
//   ./reader_strings_test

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

static bool parses(const char* text)
{
	Reader reader;
	std::string error;
	return reader.parse(text, -1, &error);
}

static void test_escapes()
{
	Reader reader;
	std::string error;
	std::string v;

	// { "p":"C:\\", "q":"\\\"", "k\\":"x", "k\"":"y" }
	check(reader.parse("{\"p\":\"C:\\\\\",\"q\":\"\\\\\\\"\",\"k\\\\\":\"x\",\"k\\\"\":\"y\"}", -1, &error), "strings with escapes");
	Proxy root = reader.get_root();
	check(root.size() == 4, "number of keys");
	check(root.get_child("p").try_get(v) && v == "C:\\\\", "value ending with backslash");
	check(root.get_child("q").try_get(v) && v == "\\\\\\\"", "value with backslash and quote");

	// keys are compared with the escape codes
	check(root.get_child("k\\\\").try_get(v) && v == "x", "key ending with backslash");
	check(root.get_child("k\\\"").try_get(v) && v == "y", "key ending with quote");
	check(root.get_child(HashedKeyStripped::from_string("k\\\\")).try_get(v) && v == "x", "stripped key");

	check(!parses("\"a\\\""), "the only closing quote is escaped");
	check(!parses("\"a\\"), "ends inside escape code");
	check(!parses("{\"a\\"), "key ends inside escape code");
}

static void test_truncated()
{
	const char* truncated[] = { "[", "{", "[1", "[1,", "[1,2,", "{\"a\"", "{\"a\":", "{\"a\":1", "{\"a\":1,", "[[1]", "[[1],", "{\"a\":{}", "[ ", "{ // x\n" };
	for (const char* s : truncated)
		check(!parses(s), s);

	// still fine, including the trailing comma extension
	const char* complete[] = { "[]", "{}", "[ ]", "{ }", "[1,2]", "[1,2,]", "{\"a\":1}", "{\"a\":1,}", "[[],{}]" };
	for (const char* s : complete)
		check(parses(s), s);
}

int main()
{
	test_escapes();
	test_truncated();

	if (g_failures == 0)
		puts("all tests passed");
	return g_failures == 0 ? 0 : 1;
}
