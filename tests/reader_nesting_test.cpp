// Tests that nested objects and arrays keep their own children:
//   g++ -std=c++17 -g -fsanitize=address,undefined -Isrc src/ok_json_reader.cpp tests/reader_nesting_test.cpp -o reader_nesting_test
//   ./reader_nesting_test

#include "ok_json_reader.h"

#include <cstdio>
#include <string>

using namespace OkJsonReader;

// writes the tree back as compact json (strings and numbers as they are in the text)
static void dump(const Proxy& p, std::string& out)
{
	Type type = p.debug_get_type();
	if (type == e_object || type == e_array)
	{
		out += type == e_object ? '{' : '[';
		for (int i = 0; i < p.size(); ++i)
		{
			if (i != 0)
				out += ',';
			if (type == e_object)
			{
				TextSpan key = p.get_key(i);
				out += '"' + std::string(key._b, key._e) + "\":";
			}
			dump(p.get_child(i), out);
		}
		out += type == e_object ? '}' : ']';
	}
	else if (type == e_null)
	{
		out += "null";
	}
	else
	{
		TextSpan raw = p.debug_get_as_raw_string();
		std::string text(raw._b, raw._e);
		out += type == e_string ? '"' + text + '"' : text;
	}
}

static int check_same(const std::string& text)
{
	Reader reader;
	std::string error;
	std::string out;
	if (reader.parse(text.data(), (int)text.size(), &error))
		dump(reader.get_root(), out);
	if (out == text)
		return 0;

	printf("FAILED: %s (%d characters)\n", text.substr(0, 40).c_str(), (int)text.size());
	return 1;
}

// the reader guesses how much memory it needs from samples, it has to work when the guess is wrong
static int test_misleading_sizes()
{
	int failures = 0;

	// around the size where it starts to use samples (4096)
	for (int length = 4080; length < 4110; ++length)
		failures += check_same("[1,\"" + std::string(length - 7, 'x') + "\"]");

	std::string values;
	std::string members;
	for (int i = 0; i < 5000; ++i)
	{
		values += "[1],";
		members += "\"a\":{\"b\":1},";
	}

	// looks like a lot more than there is
	failures += check_same("[\"" + std::string(100000, ',') + "\"]");
	failures += check_same("[\"" + std::string(100000, ':') + "\",\"" + std::string(100000, '{') + "\"]");

	// looks like less than there is, all values are close together in a long text
	const std::string filler = '"' + std::string(3000000, 'x') + '"';
	failures += check_same("[" + filler + "," + values + filler + "]");
	failures += check_same("{\"c\":" + filler + "," + members + "\"d\":" + filler + "}");
	return failures;
}

static int test_out_of_range()
{
	const char* documents[] = { "{}", "[]", "{\"a\":1}", "[1]", "[[1,2],{\"a\":1}]", "1", "\"text\"", "null" };
	int failures = 0;
	for (const char* text : documents)
	{
		Reader reader;
		std::string error;
		reader.parse(text, -1, &error);
		Proxy root = reader.get_root();

		const int indices[] = { -2147483647 - 1, -1, root.size(), root.size() + 1, 2147483647 };
		for (int i : indices)
		{
			TextSpan key = root.get_key(i);
			if (root.get_child(i).debug_get_type() != e_null || key._b != nullptr || key._e != nullptr)
			{
				++failures;
				printf("FAILED: index %d in %s\n", i, text);
			}
		}

		// only objects have keys
		if (root.debug_get_type() != e_object && root.get_key(0)._b != nullptr)
		{
			++failures;
			printf("FAILED: key in %s\n", text);
		}
	}
	return failures;
}

int main()
{
	// compact json, should come back exactly the same
	const char* documents[] = {
		"[]",
		"{}",
		"[[],[[]],{},[{}]]",
		"[1,[2,[3,4],5],[6],7]",
		"{\"a\":{\"b\":{\"c\":1,\"d\":2},\"e\":3},\"f\":4}",
		"{\"a\":[1,{\"b\":[2,3],\"c\":[]},4],\"d\":{\"e\":[{\"f\":5},{\"g\":6}]},\"h\":null}",
		"[{\"a\":1,\"b\":[true,false]},{\"a\":2,\"b\":[\"x\",[\"y\"]]},3]",
	};

	int failures = 0;
	Reader reused;
	for (const char* text : documents)
	{
		// also with a reader that has been used before, and that failed in the middle of nested values
		Reader fresh;
		Reader* readers[] = { &fresh, &reused };
		for (Reader* reader : readers)
		{
			std::string error;
			std::string out;
			if (reader->parse(text, -1, &error))
				dump(reader->get_root(), out);
			if (out != text)
			{
				++failures;
				printf("FAILED: got %s expected %s\n", out.c_str(), text);
			}
		}

		std::string error;
		if (reused.parse("[1,{\"a\":[2,{\"b\":3,", -1, &error))
		{
			++failures;
			puts("FAILED: truncated text was accepted");
		}
	}

	failures += test_out_of_range();
	failures += test_misleading_sizes();

	if (failures == 0)
		puts("all tests passed");
	return failures == 0 ? 0 : 1;
}
