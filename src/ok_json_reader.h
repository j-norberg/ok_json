// ok_json 0.3.0, https://github.com/j-norberg/ok_json
#ifndef OK_JSON_READER_H
#define OK_JSON_READER_H

#include <cstdint>
#include <vector>
#include <string>

namespace OkJsonReader
{
	const uint32_t k_fnv1a_offset_basis = 0x811c9dc5; // FNV-1a to speed up key-value access

	enum Type
	{
		e_object,
		e_array,
		e_int,		// 42 (only digits)
		e_number,	// 42.42e2 (has a fraction or an exponent)
		e_string,
		e_true,
		e_false,
		e_null,
		e_missing	// no such key or index, or the text could not be parsed
	};

	enum class Error : uint8_t
	{
		none,

		expected_value,
		expected_end_of_text, // there is something after the value
		expected_true,
		expected_false,
		expected_null,

		// numbers
		expected_digit_after_minus,
		expected_digit_after_point,
		expected_digit_in_exponent,

		// strings and keys
		expected_end_of_string,
		control_character_in_string,
		invalid_escape,
		invalid_hex_digit,

		// objects and arrays
		expected_key,
		expected_end_of_key,
		expected_colon,
		expected_comma_in_object,
		expected_comma_in_array,
		nested_too_deep,

		invalid_comment
	};

	struct ParseError
	{
		Error _code = Error::none;
		int32_t _offset = 0; // in bytes from the start of the text
		int32_t _line = 0; // the first line is 1
		int32_t _column = 0; // in bytes, the first column is 1
	};

	// never null, and does not allocate
	const char* get_description(Error code);

	struct Value
	{
		int32_t _b; // objects and arrays index into Parsed, all other types index into the source-text
		int32_t _e;

		// these share 32 bits, that are written once (separate bytes made the parser slower)
		Type _t : 8;
		uint32_t _has_escapes : 1; // only for strings
		uint32_t _has_fraction : 1; // only for numbers
		uint32_t _has_exponent : 1; // only for numbers

		Value(Type t = e_missing, int32_t b = -1, int32_t e = -1, bool has_escapes = false, bool has_fraction = false, bool has_exponent = false)
			:_b(b)
			,_e(e)
			,_t(t)
			,_has_escapes(has_escapes)
			,_has_fraction(has_fraction)
			,_has_exponent(has_exponent)
		{
		}
	};

	struct Key
	{
		int32_t _b; // string from text
		int32_t _e;
		uint32_t _h;
	};

	struct KvP
	{
		Key _k;
		Value _v;
	};

	struct TextSpan
	{
		const char* _b;
		const char* _e;

		TextSpan()
		{
			_b = nullptr;
			_e = nullptr;
		}

		TextSpan(const char* b, const char* e)
		{
			_b = b;
			_e = e;
		}

		TextSpan(const char* v)
		{
			_b = v;
			while (*v != 0)
				++v;

			_e = v;
		}
	};

	struct Parsed
	{
		TextSpan _text; // strings index into source-text
		std::vector<Value> _array_values; // arrays index into here
		std::vector<KvP> _object_kvps; // objects index into here
		Value _root;
	};

	///////////////////////////////////////////////////////////////////////////////////////
	///////////////////////////////////////////////////////////////////////////////////////
	///////////////////////////////////////////////////////////////////////////////////////

	// Maybe allow these to be created from text-spans too (to embed all in one string)
	struct HashedKey
	{
		const char* _b = nullptr;
		uint32_t _h = k_fnv1a_offset_basis; // hash
		int32_t _s = 0;

		// key has to include escape codes (to match json-file)
		HashedKey(const char* text);
	};

	// same as above but forget about full text
	// another key with the same hash and length is also seen as a match, use HashedKey for text that is not trusted
	struct HashedKeyStripped
	{
		uint32_t _h; // hash
		int32_t _s; // size

		// key to include escape codes (to match json-file)
		static HashedKeyStripped from_string(const char* text);
	};

	struct Reader;

	// "proxy" objects, used on "parsed" data
	struct Proxy
	{
		Type get_type() const;
		Type debug_get_type() const { return get_type(); } // old name
		TextSpan debug_get_as_raw_string() const; // available for all types (not objects or arrays) "raw" means that escape codes are still in here

		// false if the type is e_missing
		bool exists() const;

		// true for null in the text, false if the value does not exist
		bool is_null() const;

		// applies escape-codes, the result is utf8
		// (unpaired surrogates become U+FFFD, invalid escape-codes are kept as they are but those are errors in parse)
		static std::string unescape(TextSpan text);

		// true for a string with escape-codes, when false the TextSpan is already the final text
		bool has_escapes() const;

		// how the number is written, 1.0 has a fraction and 1e3 has an exponent
		bool has_fraction() const;
		bool has_exponent() const;

		// return false (and leave v as it is) if the value has another type
		bool try_get(TextSpan& v) const; // points to the source-text, no allocation, escape-codes are still in here
		bool try_get(std::string& v) const; // copy with escape-codes applied (do not unescape again)
		bool try_get(bool& v) const;

		// numbers are converted from the source-text each time
		// integers are exact, false if the number does not fit or is not whole (2.0 and 2e3 are whole, 2.5 is not)
		bool try_get(int& v) const;
		bool try_get(unsigned int& v) const;
		bool try_get(long& v) const;
		bool try_get(unsigned long& v) const;
		bool try_get(long long& v) const;
		bool try_get(unsigned long long& v) const;
		bool try_get(double& v) const;
		bool try_get(float& v) const;
		bool try_get_number_text(TextSpan& v) const; // the number as it is written, for any size

		int size() const; // valid for string, array and object only
		TextSpan get_key(int i) const; // valid for object only, otherwise (or if out of range) _b and _e are nullptr
		Proxy get_child(int i) const; // valid for array and object only, otherwise (or if out of range) the result does not exist
		Proxy get_child(HashedKey key_string) const; // valid only for object, get value by key
		Proxy get_child(HashedKeyStripped key) const; // same as above but skips full string-compare (only hash + length)

	private:
		Proxy(Value value, const Parsed* parsed);
		bool keys_same(const HashedKey& a, const Key& b) const;
		TextSpan get_text() const; // not for objects and arrays

		Value _value;
		const Parsed* _parsed;

		friend Reader;
	};

	///////////////////////////////////////////////////////////////////////////////////////
	///////////////////////////////////////////////////////////////////////////////////////
	///////////////////////////////////////////////////////////////////////////////////////

	// parser
	struct Reader
	{
		// returns false if there is an error, use get_error to find out more
		// can be called again, this makes proxy-objects from the previous text invalid
		bool parse(const char* text, int text_length = -1);

		// from the latest parse, the code is Error::none if it worked
		ParseError get_error() const;

		// warning, the proxy-objects will point to the submitted text above
		Proxy get_root();

	private:
		Parsed _parsed;
		ParseError _error;

		// only used while parsing, kept here to reuse the memory
		std::vector<KvP> _object_stack;
		std::vector<Value> _array_stack;
	};

	void debug_print_tree(const Proxy& p);
}

#endif // OK_JSON_READER_H
