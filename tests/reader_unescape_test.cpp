// Tests for escape codes in the reader, and that strings survive writer -> reader:
//   g++ -std=c++17 -g -fsanitize=address,undefined -Isrc src/ok_json_reader.cpp src/ok_json_writer.cpp tests/reader_unescape_test.cpp -o reader_unescape_test
//   ./reader_unescape_test

#include "ok_json_reader.h"
#include "ok_json_writer.h"

#include <cstdio>
#include <string>

using namespace OkJsonReader;

static int g_failures = 0;

static void check(bool ok, const std::string& what)
{
	if (!ok)
	{
		++g_failures;
		printf("FAILED: %s\n", what.c_str());
	}
}

// "raw" is the text between the quotes
static void check_string(const std::string& raw, const std::string& expected, bool has_escapes = true)
{
	std::string text = '"' + raw + '"';
	Reader reader;
	std::string error;
	check(reader.parse(text.data(), (int)text.size(), &error), "parse " + raw);
	Proxy root = reader.get_root();

	std::string decoded;
	check(root.try_get(decoded) && decoded == expected, "decoded " + raw);
	check(root.has_escapes() == has_escapes, "has_escapes " + raw);

	// the span is not changed, and points into the source-text
	TextSpan span;
	check(root.try_get(span) && span._b == text.data() + 1 && std::string(span._b, span._e) == raw, "span " + raw);
	check(Proxy::unescape(span) == expected, "unescape " + raw);
}

static void test_decode()
{
	check_string("", "", false);
	check_string("plain / text", "plain / text", false);
	check_string("\xc3\xa5", "\xc3\xa5", false);

	check_string("\\\"\\\\\\/\\b\\f\\n\\r\\t", "\"\\/\b\f\n\r\t");
	check_string("a\\nb", "a\nb");
	check_string("\\\\n", "\\n"); // escaped backslash followed by n

	// 1, 2, 3 and 4 bytes of utf8
	check_string("\\u0041", "A");
	check_string("\\u00e9\\u00E9", "\xc3\xa9\xc3\xa9");
	check_string("\\u20ac", "\xe2\x82\xac");
	check_string("x\\ud83d\\ude00y", "x\xf0\x9f\x98\x80y");
	check_string("\\u0000", std::string(1, '\0'));
	check_string("\\u007f\\u0080\\u07ff\\u0800\\uffff", "\x7f\xc2\x80\xdf\xbf\xe0\xa0\x80\xef\xbf\xbf");

	// unpaired surrogates
	check_string("\\ud83d", "\xef\xbf\xbd");
	check_string("\\ude00", "\xef\xbf\xbd");
	check_string("\\ud83dx", "\xef\xbf\xbdx");
	check_string("\\ud83d\\u0041", "\xef\xbf\xbd" "A");
	check_string("\\ud83d\\ud83d\\ude00", "\xef\xbf\xbd\xf0\x9f\x98\x80");

	// invalid escape codes are kept (they are errors in parse)
	check(Proxy::unescape("a\\qb") == "a\\qb", "invalid escape code");
	check(Proxy::unescape("\\u12") == "\\u12", "too few hex digits");
	check(Proxy::unescape("\\u12g4") == "\\u12g4", "invalid hex digit");
	check(Proxy::unescape("\\ud83d\\u12") == "\xef\xbf\xbd\\u12", "invalid after surrogate");
	check(Proxy::unescape("a\\") == "a\\", "ends with backslash");
}

static void test_other_types()
{
	Reader reader;
	std::string error;
	check(reader.parse("[1,true,null,{},[\"\\n\"]]", -1, &error), "other types");
	for (int i = 0; i < 5; ++i)
		check(!reader.get_root().get_child(i).has_escapes(), "only strings have escapes");
	check(!reader.get_root().has_escapes(), "only strings have escapes");
}

static void test_reuse()
{
	Reader reader;
	std::string error;
	check(reader.parse("[\"a\\tb\",\"c\"]", -1, &error), "reuse");

	// decodes into the memory that is already there
	std::string v(1000, 'x');
	const char* memory = v.data();
	check(reader.get_root().get_child(0).try_get(v) && v == "a\tb" && v.data() == memory, "reuse with escapes");
	check(reader.get_root().get_child(1).try_get(v) && v == "c" && v.data() == memory, "reuse without escapes");
}

static void test_round_trip()
{
	std::string all;
	for (int i = 0; i < 128; ++i)
		all.push_back((char)i);
	all += "\xc3\xa5\xf0\x9f\x98\x80\\u0041";

	OkJsonWriter::Writer writer;
	{
		OkJsonWriter::Proxy a(writer, OkJsonWriter::e_array);
		a.add(all);
	}

	Reader reader;
	std::string error;
	std::string v;
	check(reader.parse(writer._dest.data(), (int)writer._dest.size(), &error), "parse written text");
	check(reader.get_root().get_child(0).try_get(v) && v == all, "round trip");
}

int main()
{
	static_assert(sizeof(Value) == 12 && sizeof(KvP) == 24, "these are stored for every value, keep them small");

	test_decode();
	test_other_types();
	test_reuse();
	test_round_trip();

	if (g_failures == 0)
		puts("all tests passed");
	return g_failures == 0 ? 0 : 1;
}
