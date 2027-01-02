// Tests for the error descriptions from the reader:
//   g++ -std=c++17 -g -fsanitize=address,undefined -Isrc src/ok_json_reader.cpp tests/reader_errors_test.cpp -o reader_errors_test
//   ./reader_errors_test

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

static void check_error(const std::string& text, const std::string& expected)
{
	Reader reader;
	bool ok = reader.parse(text.c_str());
	ParseError error = reader.get_error();
	std::string got = "line: " + std::to_string(error._line) + ", col: " + std::to_string(error._column) + " desc: " + get_description(error._code);

	// find the same place from the start of the line
	size_t line_start = 0;
	for (int i = 1; i < error._line; ++i)
		line_start = text.find('\n', line_start) + 1;

	if (ok || got != expected || error._offset != (int)line_start + error._column - 1)
	{
		++g_failures;
		printf("FAILED: %s got %s (offset %d) expected %s\n", text.substr(0, 40).c_str(), got.c_str(), error._offset, expected.c_str());
	}
}

static void test_get_error()
{
	Reader reader;
	check(reader.get_error()._code == Error::none, "before parse");

	check(!reader.parse("{\n\"a\": tru }"), "error");
	ParseError error = reader.get_error();
	check(error._code == Error::expected_true && error._offset == 8 && error._line == 2 && error._column == 7, "all parts of an error");

	// columns and offsets are in bytes
	check(!reader.parse("[\"\xc3\xa5\" 1]"), "error after utf8");
	error = reader.get_error();
	check(error._code == Error::expected_comma_in_array && error._offset == 6 && error._column == 7, "utf8 before an error");

	check(reader.parse("[]"), "parse again");
	error = reader.get_error();
	check(error._code == Error::none && error._offset == 0 && error._line == 0 && error._column == 0, "no error is left");
}

int main()
{
	test_get_error();

	// there is more text after the error
	check_error("nul", "line: 1, col: 2 desc: invalid value, expecting \"null\"");
	check_error("trux", "line: 1, col: 2 desc: invalid value, expecting \"true\"");
	check_error("[1,fals]", "line: 1, col: 5 desc: invalid value, expecting \"false\"");
	check_error("[1 2]", "line: 1, col: 4 desc: need \",\" between values");
	check_error("{\"a\" 1}", "line: 1, col: 6 desc: need \":\" after key");
	check_error("{\"a\":1 \"b\":2}", "line: 1, col: 8 desc: need \",\" between key-values");
	check_error("{a:1}", "line: 1, col: 2 desc: key needs to start with \"");
	check_error("[1,\n 2,\n x]", "line: 3, col: 2 desc: expecting value");
	check_error("[1 /x\n]", "line: 1, col: 5 desc: comment starts with //");
	check_error(std::string(513, '[') + std::string(513, ']'), "line: 1, col: 513 desc: nested too deep");

	// only space, tab, new line and carriage return can be used between values
	check_error("[\f1]", "line: 1, col: 2 desc: expecting value");
	check_error("[1\v]", "line: 1, col: 3 desc: need \",\" between values");

	// incomplete numbers
	check_error("-", "line: 1, col: 2 desc: number needs a digit after -");
	check_error("-a", "line: 1, col: 2 desc: number needs a digit after -");
	check_error("--1", "line: 1, col: 2 desc: number needs a digit after -");
	check_error("-.5", "line: 1, col: 2 desc: number needs a digit after -");
	check_error("1.", "line: 1, col: 3 desc: number needs a digit after .");
	check_error("1.e5", "line: 1, col: 3 desc: number needs a digit after .");
	check_error("[0.,1]", "line: 1, col: 4 desc: number needs a digit after .");
	check_error("1e", "line: 1, col: 3 desc: number needs a digit in the exponent");
	check_error("1E+", "line: 1, col: 4 desc: number needs a digit in the exponent");
	check_error("1e-+5", "line: 1, col: 4 desc: number needs a digit in the exponent");
	check_error("1e+-5", "line: 1, col: 4 desc: number needs a digit in the exponent");
	check_error("{\"a\":-}", "line: 1, col: 7 desc: number needs a digit after -");
	check_error("01", "line: 1, col: 2 desc: expecting EOF");
	check_error("-01", "line: 1, col: 3 desc: expecting EOF");

	// strings and keys
	const std::string control = "control characters (like new line and tab) need escape codes in strings";
	check_error("\"a\nb\"", "line: 1, col: 3 desc: " + control);
	check_error("[\"\t\"]", "line: 1, col: 3 desc: " + control);
	check_error("{\"a\x1f\":1}", "line: 1, col: 4 desc: " + control);
	check_error("\"a\\\n\"", "line: 1, col: 4 desc: invalid escape code");
	check_error("\"\\q\"", "line: 1, col: 3 desc: invalid escape code");
	check_error("\"\\x41\"", "line: 1, col: 3 desc: invalid escape code");
	check_error("\"\\U0041\"", "line: 1, col: 3 desc: invalid escape code");
	check_error("{\"\\q\":1}", "line: 1, col: 4 desc: invalid escape code");
	check_error("\"\\u\"", "line: 1, col: 4 desc: escape code \\u needs 4 hex digits");
	check_error("\"\\u12\"", "line: 1, col: 6 desc: escape code \\u needs 4 hex digits");
	check_error("\"\\u12g4\"", "line: 1, col: 6 desc: escape code \\u needs 4 hex digits");
	check_error("{\"\\u004\":1}", "line: 1, col: 8 desc: escape code \\u needs 4 hex digits");
	check_error("\"\\", "line: 1, col: 3 desc: string needs to end with \"");
	check_error("\"\\u00", "line: 1, col: 6 desc: string needs to end with \"");

	// the text ends too early
	check_error("", "line: 1, col: 1 desc: expecting value");
	check_error("[1,", "line: 1, col: 4 desc: expecting value");
	check_error("[1", "line: 1, col: 3 desc: need \",\" between values");
	check_error("\"abc", "line: 1, col: 5 desc: string needs to end with \"");
	check_error("{\"a", "line: 1, col: 4 desc: key needs to end with \"");

	// only the end is wrong
	check_error("1 2", "line: 1, col: 3 desc: expecting EOF");
	check_error("[1]]", "line: 1, col: 4 desc: expecting EOF");

	if (g_failures == 0)
		puts("all tests passed");
	return g_failures == 0 ? 0 : 1;
}
