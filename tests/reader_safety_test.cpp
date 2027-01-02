// Regression tests for memory-safety in the reader, best run with sanitizers:
//   g++ -std=c++11 -g -fsanitize=address,undefined -Isrc src/ok_json_reader.cpp tests/reader_safety_test.cpp -o reader_safety_test
//   ./reader_safety_test

#include "ok_json_reader.h"

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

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

// parses from a heap-block of the exact size (no terminating 0), so that sanitizers catch any read past the end
static bool parse_exact(const std::string& text, double* number = nullptr)
{
	std::vector<char> exact(text.begin(), text.end());
	Reader reader;
	bool ok = reader.parse(exact.data(), (int)exact.size());
	if (ok && number != nullptr)
		ok = reader.get_root().try_get(*number);
	return ok;
}

static void test_exponents()
{
	double v = 0;
	check(parse_exact("1e9999999999999999999", &v) && std::isinf(v), "huge exponent");
	check(parse_exact("1e-9999999999999999999", &v) && v == 0.0, "huge negative exponent");
	check(parse_exact("0e9999999999999999999", &v) && v == 0.0, "zero with huge exponent");
	check(parse_exact("1e19", &v) && v == 1e19, "last exponent in table");
	check(parse_exact("1e20", &v) && v == 1e20, "first exponent outside table");
	check(parse_exact("25e-1", &v) && v == 2.5, "negative exponent");
}

static void test_end_of_text()
{
	// every prefix has to be safe to parse, the result does not matter here
	const std::string text = "{\"a\":[1,-2.5e+3,true,false,null],//c\n\"b\":{\"c\":\"d\\n\"}} // end";
	for (size_t i = 0; i <= text.size(); ++i)
		parse_exact(text.substr(0, i));
	check(parse_exact(text), text);

	double v = 0;
	check(parse_exact("12", &v) && v == 12.0, "number at end of text");

	const char* literals[] = { "true", "false", "null" };
	for (const char* literal : literals)
	{
		std::string s = literal;
		check(parse_exact(s), s);
		for (size_t i = 0; i < s.size(); ++i)
			check(!parse_exact(s.substr(0, i)), "cut off " + s);
	}

	// the text continues, but the submitted length does not include it
	Reader reader;
	check(!reader.parse("true", 2), "length is respected");
}

// strings are read 16 characters at a time on some processors, so try all positions in and around that
static void test_long_strings()
{
	for (int length = 0; length < 50; ++length)
	{
		std::string plain(length, 'a');
		check(parse_exact("\"" + plain + "\""), "long string");
		check(!parse_exact("\"" + plain), "long string without end");

		for (int position = 0; position < length; ++position)
		{
			for (int c = 0; c < 256; ++c)
			{
				std::string text = "\"" + plain + "\"";
				text[1 + position] = (char)c;
				std::vector<char> exact(text.begin(), text.end());

				Reader reader;
				bool ok = reader.parse(exact.data(), (int)exact.size());
				ParseError error = reader.get_error();
				if (c < 0x20)
					check(!ok && error._code == Error::control_character_in_string && error._offset == 1 + position, "control character in long string");
				else if (c == '\"')
					check(!ok && error._offset == 2 + position, "quote in long string"); // ends here
				else if (c == '\\')
					check(!ok && error._offset == (position + 1 < length ? 2 : 3) + position, "backslash in long string"); // \a is an error, and \" does not end the string
				else
					check(ok && reader.get_root().size() == length, "other character in long string");
			}

			std::string escaped = plain;
			escaped.replace(position, 1, "\\n");
			std::string expected = plain;
			expected[position] = '\n';
			std::string text = "\"" + escaped + "\"";
			Reader reader;
			std::string v;
			check(reader.parse(text.c_str()) && reader.get_root().has_escapes() && reader.get_root().try_get(v) && v == expected, "escape code in long string");
		}
	}
}

static void test_comments()
{
	check(parse_exact("1//"), "empty comment at end of text");
	check(parse_exact("1 // x"), "comment at end of text");
	check(parse_exact("// x\n// y\r\n[1, // z\n2]"), "comments between values");
	check(!parse_exact("// x"), "only a comment");
	check(!parse_exact("1 /"), "half a comment");
	check(!parse_exact("1 /x"), "bad comment");

	const char* unterminated[] = { "[//x", "{//x", "[1//x", "[1,//x", "{\"a\"//x", "{\"a\"://x" };
	for (const char* s : unterminated)
		parse_exact(s);
}

static void test_depth()
{
	const int k_limit = 512;
	check(parse_exact(std::string(k_limit, '[') + std::string(k_limit, ']')), "nesting at limit");
	check(!parse_exact(std::string(k_limit + 1, '[') + std::string(k_limit + 1, ']')), "nesting above limit");
	check(!parse_exact(std::string(1000000, '[')), "very deep array");

	std::string objects;
	for (int i = 0; i < 100000; ++i)
		objects += "{\"a\":";
	check(!parse_exact(objects), "very deep object");

	// siblings do not add to the depth
	std::string siblings = "[";
	for (int i = 0; i < 2000; ++i)
		siblings += "[],{},";
	check(parse_exact(siblings + "[]]"), "many siblings");
}

int main()
{
	test_exponents();
	test_end_of_text();
	test_long_strings();
	test_comments();
	test_depth();

	if (g_failures == 0)
		puts("all tests passed");
	return g_failures == 0 ? 0 : 1;
}
