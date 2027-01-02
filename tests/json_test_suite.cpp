// Runs the files in https://github.com/nst/JSONTestSuite (get it first, it is not included here):
//   g++ -std=c++17 -g -fsanitize=address,undefined -Isrc src/ok_json_reader.cpp tests/json_test_suite.cpp -o json_test_suite
//   ./json_test_suite path/to/JSONTestSuite/test_parsing

#include "ok_json_reader.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <string>

// these are invalid json, but accepted on purpose
static const std::set<std::string> k_extensions = {
	// trailing comma
	"n_array_extra_comma.json",
	"n_array_number_and_comma.json",
	"n_object_lone_continuation_byte_in_key_and_trailing_comma.json",
	"n_object_trailing_comma.json",

	// comment
	"n_object_trailing_comment_slash_open.json",
};

int main(int argc, char** argv)
{
	if (argc != 2)
	{
		puts("expecting the path to JSONTestSuite/test_parsing");
		return 1;
	}

	int valid = 0;
	int invalid = 0;
	int undefined = 0;
	int extensions = 0;
	int failures = 0;
	for (const auto& entry : std::filesystem::directory_iterator(argv[1]))
	{
		if (entry.path().extension() != ".json")
			continue;

		std::string name = entry.path().filename().string();
		std::ifstream file(entry.path(), std::ios::binary);
		std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());

		OkJsonReader::Reader reader;
		bool accepted = reader.parse(text.data(), (int)text.size());

		// the first letter is what to expect
		bool expected = accepted;
		switch (name[0])
		{
		case 'y': // has to be accepted
			++valid;
			expected = true;
			break;

		case 'n': // has to be rejected
			++invalid;
			expected = k_extensions.count(name) != 0;
			extensions += expected;
			break;

		default: // up to the parser, but it should not crash
			++undefined;
			break;
		}

		if (accepted != expected)
		{
			++failures;
			printf("FAILED: %s was %s %s\n", name.c_str(), accepted ? "accepted" : "rejected", OkJsonReader::get_description(reader.get_error()._code));
		}
	}

	printf("valid: %d, invalid: %d (%d accepted on purpose), up to the parser: %d\n", valid, invalid, extensions, undefined);
	if (valid == 0 || invalid == 0 || extensions != (int)k_extensions.size())
	{
		puts("FAILED: files are missing");
		return 1;
	}

	if (failures == 0)
		puts("all tests passed");
	return failures == 0 ? 0 : 1;
}
