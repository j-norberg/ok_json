# ok_json

A json parser (reader writer) with the goal of minimizing allocations.

- Strings are not copied while parsing, they point into the source text.
- Objects and arrays are stored in two flat vectors, not one allocation each.
- No dependencies except the C++ standard library.

## Getting started

Add the files in `src` to your project. The reader and the writer are independent, so you can use only one of them. Needs C++11 or later. Tested with GCC, Clang and MSVC.

## Reading

```cpp
#include "ok_json_reader.h"

#include <cstdio>
#include <string>

int main()
{
	const char* text = R"({
		"name": "Ada",
		"age": 36,
		"tags": ["math", "code"]
	})";

	OkJsonReader::Reader reader;
	if (!reader.parse(text)) // or parse(text, length) if the text is not null-terminated
	{
		OkJsonReader::ParseError error = reader.get_error();
		printf("line %d, column %d: %s\n", error._line, error._column, get_description(error._code));
		return 1;
	}

	OkJsonReader::Proxy root = reader.get_root();

	std::string name;
	if (root.get_child("name").try_get(name))
		printf("name: %s\n", name.c_str());

	int age = 0;
	if (root.get_child("age").try_get(age))
		printf("age: %d\n", age);

	OkJsonReader::Proxy tags = root.get_child("tags");
	for (int i = 0; i < tags.size(); ++i)
	{
		std::string tag;
		if (tags.get_child(i).try_get(tag))
			printf("tag: %s\n", tag.c_str());
	}

	// all keys in an object
	for (int i = 0; i < root.size(); ++i)
	{
		OkJsonReader::TextSpan key = root.get_key(i);
		printf("key: %.*s\n", (int)(key._e - key._b), key._b);
	}
}
```

`try_get` returns `false` if the value has another type, if the key does not exist, or if a number does not fit in the type you ask for.

`exists` tells if a key was found, and `is_null` if the value is `null`:

```cpp
OkJsonReader::Proxy nickname = root.get_child("nickname");
if (!nickname.exists())
	puts("no nickname in the text");
else if (nickname.is_null())
	puts("nickname is null");
```

Use `get_type` to handle values of any type, for example in a `switch`. The type is `e_missing` if the value does not exist.

`exists` also works in several steps. `root.get_child("a").get_child("b")` does not exist if any of the keys is missing.

### Strings without copying

`try_get` with a `TextSpan` never allocates, but the span still has the escape codes (like `\n`) from the source text. Use `has_escapes` to know if that matters:

```cpp
OkJsonReader::TextSpan span;
if (value.try_get(span))
{
	if (!value.has_escapes())
		use(span._b, span._e); // already the final text
	else
		use(OkJsonReader::Proxy::unescape(span)); // makes a copy
}
```

`try_get` with a `std::string` always gives the final text, do not unescape it again.

### Good to know

- **Errors:** `get_error` has a code, line, column and offset for the latest `parse`. Line and column start at 1, and the offset at 0. Columns and offsets are in bytes. Nothing is printed or allocated for errors.
- **Lifetime:** the source text and the `Reader` have to stay alive (and not be moved) for as long as you use a `Proxy` or `TextSpan`.
- **Reuse:** you can parse again with the same `Reader`, which reuses its memory. Do not use any `Proxy` from the previous text after that.
- **Out of range:** `get_child` gives a value that does not exist and `get_key` gives an empty span (with `_b == nullptr`) if the index is out of range.
- **Keys** are compared as they are in the source text, including escape codes. If a key occurs more than once, the first one is used.
- **Numbers** are converted each time you call `try_get`, so keep the result if you need it many times.
  - All integer types can be used, and are exact. `try_get` returns `false` if the number does not fit, or is not whole (`2.0` and `2e3` are whole, `2.5` is not).
  - `double` gives the nearest possible value, so a `double` from the writer reads back as exactly the same.
  - `try_get_number_text` gives the number as it is written, for example to use with a library for larger numbers.
- **Nesting** is limited to 512 levels.
- **Strings** have to follow the json standard. Invalid escape codes are errors, and so are control characters (like new line and tab) without escape code. Invalid utf8 is not detected.
- **Extensions:** `//` comments and trailing commas are accepted.

## Writing

```cpp
#include "ok_json_writer.h"

#include <cstdio>

int main()
{
	using namespace OkJsonWriter;

	Writer writer;
	{
		Proxy root(writer, e_object);
		root.add("Ada", "name"); // the value is first, then the key
		root.add(36, "age");
		{
			Proxy tags(writer, e_array, "tags");
			tags.add("math"); // no key in arrays
			tags.add("code");
		} // closes the array
		root.add(true, "active");
	} // closes the object

	if (writer.has_error())
		return 1; // something was added in the wrong place, and skipped

	fwrite(writer._dest.data(), 1, writer._dest.size(), stdout);
}
```

Output:

```json
{"name":"Ada","age":36,"tags":["math","code"],"active":true}
```

- Objects and arrays are closed when their `Proxy` goes out of scope, so the text is complete after that.
- A `Proxy` can be returned from a function, but not copied. Pass it by reference to other functions.
- `_dest` is not null-terminated. Use `_dest.size()`, also when passing it to `Reader::parse`.
- Strings and keys are escaped for you. Text should be utf8.
- All integer types are written exactly, also 64-bit. Many json parsers read numbers as `double`, which is not exact above 2^53. Consider writing large ids as strings.
- Use `add(nullptr, "key")` to write `null`. A `const char*` that is `nullptr` is also written as `null`, and so are `nan` and `inf`.

## Tests

Each file in `tests` is a small program, with the command to build it at the top. GitHub Actions runs them for every pull request, with GCC, Clang and MSVC. It also runs [JSONTestSuite](https://github.com/nst/JSONTestSuite), where the only invalid files that are accepted have comments or trailing commas.

## License

MIT, see [LICENSE](LICENSE).
