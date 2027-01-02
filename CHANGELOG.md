# Changelog

## Unreleased

### Faster

- Strings are read 16 characters at a time on 64-bit ARM processors, like Apple silicon.

## 0.3.0 - 2027-01-02

The first release. Text written by earlier versions started with `// ok_json 0.2`, so changes are compared to that.

### Changes that can affect your code

**Reader**

- `parse` has no parameter for an error string, use `get_error` instead. It has a code, line, column and offset. Nothing is printed.
- `try_get` with a `std::string` gives the final text, without escape codes. Do not call `unescape` on it.
- The type of a value that does not exist is `e_missing`, it was `e_null`.
- `try_get` with an `int` returns `false` if the number does not fit or is not whole.
- These are errors now: text that ends too early, numbers with missing digits (like `1.`), invalid escape codes, control characters in strings, and more than 512 levels of nesting.
- Parsing again with the same `Reader` makes every `Proxy` from the previous text invalid.

**Writer**

- The text no longer starts with a comment.
- Strings and keys are escaped, so do not escape them yourself.
- Values in the wrong place (like in an object without a key) are skipped. `add` then returns `false`, and `has_error` is set.
- `Proxy` can be moved but not copied, and `get_writer` is removed.
- `double` is written with as many digits as needed to read back the same value, and `nan` and `inf` as `null`.

### Added

- Reader: `exists`, `is_null`, `get_type`, `has_escapes`, `has_fraction`, `has_exponent` and `try_get_number_text`.
- All integer types in the reader and the writer, always exact.
- `add(nullptr)` in the writer, for `null`.
- C++11 is supported, and tested with GCC, Clang and MSVC.

### Fixed

- Crashes and reads outside of the text, for text that is not valid json.
- Strings that end with a backslash.
- Wrong values for long and large numbers. `double` is always the nearest possible value.
- The first error is reported, instead of the last one.

### Faster

- Fewer allocations, and none for parsing similar texts again with the same `Reader`.
- Numbers are converted when you read them, instead of while parsing.
- Strings are read 16 characters at a time on processors with SSE2.
