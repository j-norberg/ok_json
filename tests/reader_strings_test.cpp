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
	check(root.get_child("p").try_get(v) && v == "C:\\", "value ending with backslash");
	check(root.get_child("q").try_get(v) && v == "\\\"", "value with backslash and quote");

	// keys are compared with the escape codes
	check(root.get_child("k\\\\").try_get(v) && v == "x", "key ending with backslash");
	check(root.get_child("k\\\"").try_get(v) && v == "y", "key ending with quote");
	check(root.get_child(HashedKeyStripped::from_string("k\\\\")).try_get(v) && v == "x", "stripped key");

	check(!parses("\"a\\\""), "the only closing quote is escaped");
	check(!parses("\"a\\"), "ends inside escape code");
	check(!parses("{\"a\\"), "key ends inside escape code");
}

static void test_key_hash()
{
	// these have the same hash and length
	check(HashedKey("declinate")._h == HashedKey("macallums")._h, "expected a collision");

	Reader reader;
	std::string error;
	int v = 0;
	check(reader.parse("{\"declinate\":1,\"macallums\":2,\"\xc3\xa5\":3}", -1, &error), "keys with same hash");
	check(reader.get_root().get_child("declinate").try_get(v) && v == 1, "first key with same hash");
	check(reader.get_root().get_child("macallums").try_get(v) && v == 2, "second key with same hash");
	check(reader.get_root().get_child("\xc3\xa5").try_get(v) && v == 3, "utf8 key");

	check(reader.parse("{\"declinate\":1}", -1, &error), "one of the keys");
	check(!reader.get_root().get_child("macallums").try_get(v), "missing key with same hash");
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
	test_key_hash();
	test_truncated();

	if (g_failures == 0)
		puts("all tests passed");
	return g_failures == 0 ? 0 : 1;
}
