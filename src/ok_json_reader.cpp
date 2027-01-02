#include "ok_json_reader.h"

#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <vector>
#include <string>

// all 64-bit x86 processors have SSE2
#if defined(__SSE2__) || defined(_M_X64)
#define OK_JSON_SSE2
#include <emmintrin.h>
#ifdef _MSC_VER
#include <intrin.h>
#endif
// and all 64-bit ARM processors have NEON (like Apple silicon)
#elif defined(__ARM_NEON) && defined(__AARCH64EL__)
#define OK_JSON_NEON
#include <arm_neon.h>
#endif

// text is expected to be utf8, but that is not checked

const uint32_t k_fnv1a_mul = 0x01000193;

static inline uint32_t fnv1a(uint32_t h, char c)
{
	return (h ^ (unsigned char)c) * k_fnv1a_mul;
}

namespace OkJsonReader_Private
{
	using namespace OkJsonReader;

	enum
	{
		k_power_table_size = 23,

		// objects and arrays are parsed recursively, limit the nesting to protect the stack
		k_max_parse_depth = 512
	};

	// larger exponents are clamped (more than the number of digits that fit in a text)
	const int64_t k_max_exponent = 10000000000;

	// all of these are exact as double, larger ones are not
	const double k_power_table[k_power_table_size] = {
	1e0, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7,
	1e8, 1e9, 1e10, 1e11, 1e12, 1e13, 1e14, 1e15,
	1e16, 1e17, 1e18, 1e19, 1e20, 1e21, 1e22,
	};

	// 1 for control characters, " and backslash (a table is faster than comparing)
	const bool k_special_in_string[256] = {
	1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,
	1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,
	0,0,1,0,0,0,0,0,0,0,0,0,0,0,0,0, // "
	0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
	0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
	0,0,0,0,0,0,0,0,0,0,0,0,1,0,0,0, // backslash
	// the rest is 0
	};

	// returns the first control character, " or backslash (or e if there is none)
	static const char* find_special_in_string(const char* b, const char* e)
	{
#ifdef OK_JSON_SSE2
		// 16 characters at a time
		for (; e - b >= 16; b += 16)
		{
			__m128i text = _mm_loadu_si128((const __m128i*)b);
			__m128i control = _mm_cmpeq_epi8(_mm_min_epu8(text, _mm_set1_epi8(0x1f)), text); // text <= 0x1f
			__m128i quote = _mm_cmpeq_epi8(text, _mm_set1_epi8('\"'));
			__m128i backslash = _mm_cmpeq_epi8(text, _mm_set1_epi8('\\'));
			int found = _mm_movemask_epi8(_mm_or_si128(control, _mm_or_si128(quote, backslash))); // one bit each
			if (found != 0)
			{
#ifdef _MSC_VER
				unsigned long first;
				_BitScanForward(&first, (unsigned long)found);
				return b + first;
#else
				return b + __builtin_ctz((unsigned int)found);
#endif
			}
		}
#elif defined(OK_JSON_NEON)
		// 16 characters at a time
		for (; e - b >= 16; b += 16)
		{
			uint8x16_t text = vld1q_u8((const uint8_t*)b);
			uint8x16_t control = vcltq_u8(text, vdupq_n_u8(0x20));
			uint8x16_t quote = vceqq_u8(text, vdupq_n_u8('\"'));
			uint8x16_t backslash = vceqq_u8(text, vdupq_n_u8('\\'));
			uint8x16_t special = vorrq_u8(control, vorrq_u8(quote, backslash));
			uint8x8_t packed = vshrn_n_u16(vreinterpretq_u16_u8(special), 4); // four bits each
			uint64_t found = vget_lane_u64(vreinterpret_u64_u8(packed), 0);
			if (found != 0)
				return b + __builtin_ctzll(found) / 4;
		}
#endif
		while (b < e && !k_special_in_string[(unsigned char)*b])
			++b;
		return b;
	}

	static ParseError make_error(Error code, TextSpan full_text, const char* position)
	{
		ParseError error;
		error._code = code;
		error._offset = (int32_t)(position - full_text._b);
		error._line = 1;
		error._column = 1;
		for (const char* s = full_text._b; s < position; ++s)
		{
			++error._column;
			if (*s == '\n')
			{
				++error._line;
				error._column = 1;
			}
		}
		return error;
	}

	static bool is_ws(char c)
	{
		return c == ' ' || c == '\t' || c == '\n' || c == '\r';
	}

	// guess how many object- and array-values there are, to allocate the vectors only once for most texts
	// only looks at a few samples spread over the text, so the cost does not depend on the size
	static void guess_sizes(const char* text, int text_length, size_t& object_kvps, size_t& array_values)
	{
		const int k_short_length = 4096;
		const int k_samples = 16;
		const int k_sample_size = 128;

		if (text_length <= k_short_length)
		{
			// not worth looking at the text, typical json has 10-40 characters for each value
			object_kvps = array_values = text_length / 24 + 1;
			return;
		}

		int keys = 0; // ends with ":
		int children = 0; // the first is after { or [ and the others are after ,
		for (int i = 0; i < k_samples; ++i)
		{
			const char* sample = text + (int64_t)(text_length - k_sample_size) * i / (k_samples - 1);
			char previous = 0;
			for (int j = 0; j < k_sample_size; ++j)
			{
				// no branches here, they are hard to predict
				char c = sample[j];
				keys += (c == ':') & (previous == '\"');
				children += (c == ',') | (c == '[') | (c == '{');
				previous = c;
			}
		}

		// add some margin, a bit too much is better than having to grow
		double scale = 1.125 * text_length / (k_samples * k_sample_size);
		double guess_kvps = keys * scale;
		double guess_values = children > keys ? (children - keys) * scale : 0.0;

		// the shortest possible are "":1, and 1, (strings can look like there are more)
		object_kvps = (size_t)std::fmin(guess_kvps, text_length / 5);
		array_values = (size_t)std::fmin(guess_values, text_length / 2);
	}

	// the functions below only work on numbers that are already checked by the parser

	// reads everything after the e, clamps so that the result never overflows
	static int64_t read_exponent(const char* b, const char* e)
	{
		bool negative = *b == '-';
		if (*b == '-' || *b == '+')
			++b;

		int64_t v = 0;
		for (; b < e; ++b)
		{
			v = v * 10 + (*b - '0');
			if (v > k_max_exponent)
				v = k_max_exponent;
		}
		return negative ? -v : v;
	}

	// for numbers that need more than a double to calculate, always gives the nearest double
	// text starts with the first digit that is not 0, exponent and in_fraction are for what comes before it
	static double text_to_double_slow(TextSpan text, int64_t exponent, bool in_fraction)
	{
		// more digits than this can not change the result, except that it matters if they are all 0 or not
		const int k_max_digits = 768;
		char buf[k_max_digits + 32];
		int length = 0;

		bool has_more = false;
		const char* b = text._b;
		for (; b < text._e && *b != 'e' && *b != 'E'; ++b)
		{
			if (*b == '.')
			{
				in_fraction = true;
				continue;
			}

			if (length < k_max_digits)
			{
				buf[length++] = *b;
				exponent -= in_fraction;
			}
			else
			{
				has_more |= *b != '0';
				exponent += !in_fraction;
			}
		}

		if (has_more)
		{
			buf[length++] = '1';
			--exponent;
		}

		if (b < text._e)
			exponent += read_exponent(b + 1, text._e);

		// far outside the range of a double, also with this many digits
		const int k_limit = 9999;
		if (exponent > k_limit)
			exponent = k_limit;
		if (exponent < -k_limit)
			exponent = -k_limit;

		// there is no decimal point here, since strtod expects the one from the current locale
		buf[length++] = 'e';
		buf[length++] = exponent < 0 ? '-' : '+';
		int size = (int)(exponent < 0 ? -exponent : exponent);
		for (int unit = 1000; unit > 0; unit /= 10) // k_limit has 4 digits
			buf[length++] = (char)('0' + size / unit % 10);
		buf[length] = 0;
		return strtod(buf, nullptr);
	}

	// always gives the nearest double
	static double text_to_double(TextSpan text)
	{
		const char* b = text._b;
		bool negative = *b == '-';
		if (negative)
			++b;

		// digits before the first one that is not 0
		int64_t exponent = 0;
		bool in_fraction = false;
		for (; b < text._e && (*b == '0' || *b == '.'); ++b)
		{
			if (*b == '.')
				in_fraction = true;
			else
				exponent -= in_fraction;
		}

		// the number is: digits * 10^exponent
		const char* first = b;
		int64_t first_exponent = exponent;
		bool first_in_fraction = in_fraction;
		uint64_t digits = 0;
		int count = 0;
		const int k_safe_digits = 19; // this many always fit
		for (; b < text._e && *b != 'e' && *b != 'E' && count <= k_safe_digits; ++b)
		{
			if (*b == '.')
			{
				in_fraction = true;
				continue;
			}

			++count;
			if (count <= k_safe_digits)
				digits = digits * 10 + (*b - '0');
			exponent -= in_fraction;
		}

		double v = 0;
		if (count != 0)
		{
			bool fits = count <= k_safe_digits && digits <= ((uint64_t)1 << 53);
			if (fits && b < text._e)
				exponent += read_exponent(b + 1, text._e);

			// both parts are exact, so there is only one rounding (if the compiler does not use more precision than double)
			if (fits && FLT_EVAL_METHOD == 0 && exponent > -k_power_table_size && exponent < k_power_table_size)
				v = exponent < 0 ? (double)digits / k_power_table[-exponent] : (double)digits * k_power_table[exponent];
			else
				v = text_to_double_slow({ first, text._e }, first_exponent, first_in_fraction);
		}

		return negative ? -v : v;
	}

	// returns false if it would overflow
	static bool append_digit(uint64_t& v, int digit)
	{
		const uint64_t k_max = std::numeric_limits<uint64_t>::max();
		if (v > (k_max - digit) / 10)
			return false;

		v = v * 10 + digit;
		return true;
	}

	// for numbers without fraction and exponent, returns false if the number does not fit
	static bool digits_to_integer(TextSpan text, bool& negative, uint64_t& v)
	{
		const char* b = text._b;
		negative = *b == '-';
		if (negative)
			++b;

		// this many always fit
		const int k_safe_digits = 19;
		const char* safe_end = text._e - b > k_safe_digits ? b + k_safe_digits : text._e;
		v = 0;
		for (; b < safe_end; ++b)
			v = v * 10 + (*b - '0');

		for (; b < text._e; ++b)
		{
			if (!append_digit(v, *b - '0'))
				return false;
		}
		return true;
	}

	// for all numbers, exact, returns false if the number is not whole or if it does not fit
	static bool text_to_integer(TextSpan text, bool& negative, uint64_t& v)
	{
		const char* b = text._b;
		negative = *b == '-';
		if (negative)
			++b;

		v = 0;
		int64_t zeros = 0; // not added to v yet, they could be removed by a negative exponent
		int64_t exponent = 0;
		bool in_fraction = false;
		for (; b < text._e && *b != 'e' && *b != 'E'; ++b)
		{
			if (*b == '.')
			{
				in_fraction = true;
				continue;
			}

			if (in_fraction)
				--exponent;

			if (*b == '0')
			{
				++zeros;
				continue;
			}

			for (; zeros > 0 && v != 0; --zeros)
			{
				if (!append_digit(v, 0))
					return false;
			}
			zeros = 0;

			if (!append_digit(v, *b - '0'))
				return false;
		}

		if (v == 0)
			return true;

		if (b < text._e)
			exponent += read_exponent(b + 1, text._e);

		exponent += zeros;
		if (exponent < 0)
			return false; // not whole

		for (; exponent > 0; --exponent)
		{
			if (!append_digit(v, 0))
				return false;
		}
		return true;
	}

	// for all types of integers
	template <typename T>
	static bool text_to_integer(TextSpan text, bool only_digits, T& v)
	{
		bool negative;
		uint64_t size;
		if (!(only_digits ? digits_to_integer(text, negative, size) : text_to_integer(text, negative, size)))
			return false;

		uint64_t max = (uint64_t)std::numeric_limits<T>::max();
		if (!negative)
		{
			if (size > max)
				return false;

			v = (T)size;
			return true;
		}

		if (size == 0)
		{
			v = 0;
			return true;
		}

		// the smallest one is one more than max, and unsigned types have no negative numbers
		if (!std::numeric_limits<T>::is_signed || size - 1 > max)
			return false;

		v = (T)(0 - (T)(size - 1) - 1);
		return true;
	}

	struct Parser
	{
		TextSpan _read; // read from here

		Parsed* _dest = nullptr;

		int _parse_depth = 0;

		// children of all objects and arrays that are still being parsed (innermost last)
		// shared, to avoid allocating for every object and array (owned by the reader, to reuse the memory)
		std::vector<KvP>& _object_stack;
		std::vector<Value>& _array_stack;

		// line and column are found after parsing (doing that in here made the parser slower)
		Error _error = Error::none;
		const char* _error_position = nullptr;

		Parser(std::vector<KvP>& object_stack, std::vector<Value>& array_stack)
			:_object_stack(object_stack)
			,_array_stack(array_stack)
		{
		}

		void skip_ws()
		{
			while (_read._b < _read._e)
			{
				char v = *_read._b;
				if (is_ws(v))
				{
					++_read._b;
				}
				else if (v == '/')
				{
					skip_comment(); // skip until eol, and then keep going (not technically json spec. but very useful)
					if (has_error())
						break;
				}
				else
				{
					break;
				}
			}
		}

		static bool is_hex_digit(char c)
		{
			return is_digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
		}

		// characters that need more than just being skipped in a string
		static bool is_special_in_string(char c)
		{
			return k_special_in_string[(unsigned char)c];
		}

		// call at a special character, skips a whole escape code
		// returns false at the end of the string, or (and sets error) if it is not allowed in a string
		bool skip_special()
		{
			if (_read._b == _read._e || *_read._b == '\"')
				return false;

			if (*_read._b != '\\')
			{
				set_error(Error::control_character_in_string);
				return false;
			}

			++_read._b;
			if (_read._b == _read._e)
				return false;

			switch (*_read._b)
			{
			case '\"':
			case '\\':
			case '/':
			case 'b':
			case 'f':
			case 'n':
			case 'r':
			case 't':
				++_read._b;
				return true;

			case 'u':
				++_read._b;
				for (int i = 0; i < 4 && _read._b < _read._e; ++i, ++_read._b)
				{
					if (!is_hex_digit(*_read._b))
					{
						set_error(Error::invalid_hex_digit);
						return false;
					}
				}
				return true;
			}

			set_error(Error::invalid_escape);
			return false;
		}

		// loop until "
		// returns true if there are escape codes
		bool skip_string()
		{
			bool has_escapes = false;
			for (;;)
			{
				_read._b = find_special_in_string(_read._b, _read._e);

				if (_read._b < _read._e && *_read._b == '\"')
					return has_escapes;

				if (!skip_special())
					return has_escapes;

				has_escapes = true;
			}
		}

		// same as skip_string but also calculate hash
		// loop until "
		uint32_t skip_key()
		{
			uint32_t h = k_fnv1a_offset_basis;
			for (;;)
			{
				const char* b = _read._b;
				for (; b < _read._e && !is_special_in_string(*b); ++b)
					h = fnv1a(h, *b);
				_read._b = b;

				if (b < _read._e && *b == '\"')
					return h;

				if (!skip_special())
					return h;

				for (; b < _read._b; ++b)
					h = fnv1a(h, *b);
			}
		}

		static bool is_digit(char c)
		{
			return c >= '0' && c <= '9';
		}

		// returns false (and sets error) if there is no digit here
		bool expect_digit(Error error)
		{
			if (_read._b < _read._e && is_digit(*_read._b))
				return true;

			set_error(error);
			return false;
		}

		void skip_digits()
		{
			while (_read._b < _read._e && is_digit(*_read._b))
				++_read._b;
		}

		bool has_error() const
		{
			return _error != Error::none;
		}

		// only keeps the first error, anything after that is just a consequence of it
		void set_error(Error code)
		{
			if (!has_error())
			{
				_error = code;
				_error_position = _read._b;
			}
		}

		// returns false (and sets error) if nested too deep
		bool enter_container()
		{
			if (_parse_depth >= k_max_parse_depth)
			{
				set_error(Error::nested_too_deep);
				return false;
			}

			++_parse_depth;
			return true;
		}

		Key parse_key()
		{
			if (!accept('\"'))
			{
				set_error(Error::expected_key);
				return { -1, -1, 0 };
			}

			// set start
			int key_start = (int)(_read._b - _dest->_text._b);

			// loop until "
			uint32_t key_hash = skip_key();
			if (has_error() || !accept('\"'))
			{
				set_error(Error::expected_end_of_key);
				return { -1, -1, 0 };
			}

			// set end
			int key_end = (int)(_read._b-1 - _dest->_text._b);

			return { key_start, key_end, key_hash };
		}

		Value parse_object()
		{
			if (!enter_container())
			{
				return Value();
			}

			// children of this object are on the stack from here
			size_t stack_begin = _object_stack.size();

			++_read._b; // skip '{'
			for (;;) // end of text is an error in parse_key
			{
				skip_ws();

				// empty object? (also allows for trailing comma)
				if (accept('}'))
					break;

				Key k = parse_key(); // does not touch the source-text, thus leaves escape codes
				if (has_error())
				{
					return Value();
				}

				skip_ws();
				if (!accept(':'))
				{
					set_error(Error::expected_colon);
					return Value();
				}

				Value v = parse_value();
				if (has_error())
				{
					return Value();
				}

				KvP kvp{k,v};
				_object_stack.push_back(kvp);

				skip_ws();
				if (accept('}'))
					break;

				if (!accept(','))
				{
					set_error(Error::expected_comma_in_object);
					return Value();
				}
			}

			// move kvps from stack to "parsed"
			int object_begin = (int)_dest->_object_kvps.size();
			_dest->_object_kvps.insert(_dest->_object_kvps.end(), _object_stack.begin() + stack_begin, _object_stack.end());
			int object_end = (int)_dest->_object_kvps.size();
			_object_stack.erase(_object_stack.begin() + stack_begin, _object_stack.end());

			--_parse_depth;

			return Value(e_object, object_begin, object_end);
		}

		Value parse_array()
		{
			if (!enter_container())
			{
				return Value();
			}

			// children of this array are on the stack from here
			size_t stack_begin = _array_stack.size();

			++_read._b; // skip '['

			for (;;) // end of text is an error in parse_value
			{
				skip_ws();

				// accept empty array?
				if (accept(']'))
					break;

				Value v = parse_value();
				if (has_error())
				{
					return Value();
				}

				_array_stack.push_back(v);

				skip_ws();

				// last element?
				if (accept(']'))
					break;

				if (!accept(','))
				{
					set_error(Error::expected_comma_in_array);
					return Value();
				}
			}

			// move values from stack to "parsed"
			int array_begin = (int)_dest->_array_values.size();
			_dest->_array_values.insert(_dest->_array_values.end(), _array_stack.begin() + stack_begin, _array_stack.end());
			int array_end = (int)_dest->_array_values.size();
			_array_stack.erase(_array_stack.begin() + stack_begin, _array_stack.end());

			--_parse_depth;

			return Value(e_array, array_begin, array_end);
		}

		void skip_comment()
		{
			// skip past '/'
			++_read._b;

			if (!accept('/'))
			{
				set_error(Error::invalid_comment);
				return;
			}

			// find newline
			for (; _read._b < _read._e; ++_read._b)
			{
				char v = *_read._b;
				if (v == '\n' || v == '\r')
				{
					break;
				}
			}
		}

		Value parse_string()
		{
			// skip past '"'
			++_read._b;

			// set start
			int string_start = (int)(_read._b - _dest->_text._b);

			// loop until "
			bool has_escapes = skip_string();
			if (has_error() || !accept('\"'))
			{
				set_error(Error::expected_end_of_string);
				return Value();
			}

			// set end
			int string_end = (int)(_read._b - 1 - _dest->_text._b);

			return Value(e_string, string_start, string_end, has_escapes);
		}

		// for true, false and null, call when the first character is already checked
		Value parse_literal(Type type, const char* literal, Error error)
		{
			int literal_start = (int)(_read._b - _dest->_text._b);
			++_read._b;

			// all of the characters or none of them
			const char* b = _read._b;
			for (const char* c = literal + 1; *c != 0; ++c, ++b)
			{
				if (b >= _read._e || *b != *c)
				{
					set_error(error);
					return Value();
				}
			}

			_read._b = b;
			return Value(type, literal_start, (int)(b - _dest->_text._b));
		}

		bool accept(char v1, char v2)
		{
			if (_read._b >= _read._e)
				return false;

			char v = *_read._b;
			bool r = (v == v1) || (v == v2);
			if (r)
			{
				++_read._b;
			}
			return r;
		}

		bool accept(char v)
		{
			bool r = _read._b < _read._e && *_read._b == v;
			if (r)
			{
				++_read._b;
			}
			return r;
		}

		// only checks the number, it is converted when someone asks for it
		Value parse_number()
		{
			int number_start = (int)(_read._b - _dest->_text._b);
			bool has_fraction = false;
			bool has_exponent = false;

			accept('-');
			if (!accept('0')) // no more digits after a leading zero
			{
				if (!expect_digit(Error::expected_digit_after_minus))
					return Value();

				skip_digits();
			}

			if (accept('.'))
			{
				if (!expect_digit(Error::expected_digit_after_point))
					return Value();

				skip_digits();
				has_fraction = true;
			}

			if (accept('e', 'E'))
			{
				if (!accept('-'))
				{
					accept('+');
				}

				if (!expect_digit(Error::expected_digit_in_exponent))
					return Value();

				skip_digits();
				has_exponent = true;
			}

			int number_end = (int)(_read._b - _dest->_text._b);
			Type number_type = has_fraction || has_exponent ? e_number : e_int;
			return Value(number_type, number_start, number_end, false, has_fraction, has_exponent);
		}

		Value parse_value()
		{
			skip_ws();

			// (0 is not a valid value, so end of text ends up as an error below)
			switch (_read._b < _read._e ? *_read._b : 0)
			{
			case '{': return parse_object();
			case '[': return parse_array();
			case 't': return parse_literal(e_true, "true", Error::expected_true);
			case 'f': return parse_literal(e_false, "false", Error::expected_false);
			case 'n': return parse_literal(e_null, "null", Error::expected_null);
			case '\"': return parse_string();

			case '0':
			case '1':
			case '2':
			case '3':
			case '4':
			case '5':
			case '6':
			case '7':
			case '8':
			case '9':
			case '-': // a number can start with -
				return parse_number();
			}

			set_error(Error::expected_value);
			return Value();
		}

		void parse(TextSpan text, Parsed* dest)
		{
			_dest = dest;

			_dest->_text = text;
			_read = text;

			_dest->_root = parse_value();

			// at this point we really expect EOF
			skip_ws();

			if (_read._b < _read._e)
			{
				set_error(Error::expected_end_of_text);
			}
		}
	};
}

namespace OkJsonReader
{
	const TextSpan k_array_str("array can not be viewed as string");
	const TextSpan k_object_str("object can not be viewed as string");
	const TextSpan k_null_str("null can not be viewed as string");
	const TextSpan k_missing_str("missing value can not be viewed as string");

	using namespace OkJsonReader_Private;

	const char* get_description(Error code)
	{
		switch (code)
		{
		case Error::none: return "no error";
		case Error::expected_value: return "expecting value";
		case Error::expected_end_of_text: return "expecting EOF";
		case Error::expected_true: return "invalid value, expecting \"true\"";
		case Error::expected_false: return "invalid value, expecting \"false\"";
		case Error::expected_null: return "invalid value, expecting \"null\"";
		case Error::expected_digit_after_minus: return "number needs a digit after -";
		case Error::expected_digit_after_point: return "number needs a digit after .";
		case Error::expected_digit_in_exponent: return "number needs a digit in the exponent";
		case Error::expected_end_of_string: return "string needs to end with \"";
		case Error::control_character_in_string: return "control characters (like new line and tab) need escape codes in strings";
		case Error::invalid_escape: return "invalid escape code";
		case Error::invalid_hex_digit: return "escape code \\u needs 4 hex digits";
		case Error::expected_key: return "key needs to start with \"";
		case Error::expected_end_of_key: return "key needs to end with \"";
		case Error::expected_colon: return "need \":\" after key";
		case Error::expected_comma_in_object: return "need \",\" between key-values";
		case Error::expected_comma_in_array: return "need \",\" between values";
		case Error::invalid_comment: return "comment starts with //";
		case Error::nested_too_deep: return "nested too deep";
		}
		return "";
	}

	// null-terminated, also gives the size
	static uint32_t hash_text(const char* text, int32_t& size)
	{
		uint32_t h = k_fnv1a_offset_basis;
		size = 0;
		for (; text[size] != 0; ++size)
			h = fnv1a(h, text[size]);
		return h;
	}

	HashedKeyStripped HashedKeyStripped::from_string(const char* text)
	{
		HashedKeyStripped ret;
		ret._h = hash_text(text, ret._s);
		return ret;
	}

	HashedKey::HashedKey(const char* text)
		: _b(text)
	{
		_h = hash_text(text, _s);
	}

	// Value Proxy
	Proxy::Proxy(Value value, const Parsed* parsed)
		: _value(value)
		, _parsed(parsed)
	{
	}

	Type Proxy::get_type() const
	{
		return _value._t;
	}

	TextSpan Proxy::debug_get_as_raw_string() const // still has escape characters
	{
		switch (_value._t)
		{
		case e_array: return k_array_str;
		case e_object: return k_object_str;
		case e_null: return k_null_str;
		case e_missing: return k_missing_str;
		default:break;
		}

		return get_text();
	}

	TextSpan Proxy::get_text() const
	{
		const char* text = _parsed->_text._b;
		return { text + _value._b, text + _value._e };
	}

	// reads 4 hex digits, returns -1 if there is something else
	static int32_t read_hex4(const char* b, const char* e)
	{
		if (e - b < 4)
			return -1;

		int32_t v = 0;
		for (int i = 0; i < 4; ++i)
		{
			char c = b[i];
			v *= 16;
			if (c >= '0' && c <= '9')
				v += c - '0';
			else if (c >= 'a' && c <= 'f')
				v += c - 'a' + 10;
			else if (c >= 'A' && c <= 'F')
				v += c - 'A' + 10;
			else
				return -1;
		}
		return v;
	}

	static void append_utf8(std::string& dst, int32_t code)
	{
		if (code < 0x80)
		{
			dst.push_back((char)code);
		}
		else if (code < 0x800)
		{
			dst.push_back((char)(0xc0 | (code >> 6)));
			dst.push_back((char)(0x80 | (code & 0x3f)));
		}
		else if (code < 0x10000)
		{
			dst.push_back((char)(0xe0 | (code >> 12)));
			dst.push_back((char)(0x80 | ((code >> 6) & 0x3f)));
			dst.push_back((char)(0x80 | (code & 0x3f)));
		}
		else
		{
			dst.push_back((char)(0xf0 | (code >> 18)));
			dst.push_back((char)(0x80 | ((code >> 12) & 0x3f)));
			dst.push_back((char)(0x80 | ((code >> 6) & 0x3f)));
			dst.push_back((char)(0x80 | (code & 0x3f)));
		}
	}

	// reuses the memory of dst when possible
	static void unescape_into(TextSpan text, std::string& dst)
	{
		dst.clear();

		// the result is never longer than the text (only call when needed, reserve is allowed to shrink)
		size_t lim = (size_t)(text._e - text._b);
		if (dst.capacity() < lim)
			dst.reserve(lim);

		const char* s = text._b;
		while (s < text._e)
		{
			// copy everything up to the next escape code
			const char* plain = s;
			while (s < text._e && *s != '\\')
				++s;
			dst.append(plain, s);

			if (s == text._e)
				break;

			const char* escape = s;
			++s; // skip backslash
			char c = s < text._e ? *s++ : 0;
			switch (c)
			{
			case '\"':
			case '\\':
			case '/':
				dst.push_back(c);
				break;

			case 'b': dst.push_back('\b'); break;
			case 'f': dst.push_back('\f'); break;
			case 'n': dst.push_back('\n'); break;
			case 'r': dst.push_back('\r'); break;
			case 't': dst.push_back('\t'); break;

			case 'u':
				{
					int32_t code = read_hex4(s, text._e);
					if (code < 0)
					{
						dst.append(escape, s); // invalid, keep as it is
						break;
					}
					s += 4;

					if (code >= 0xd800 && code < 0xe000)
					{
						// surrogates have to be a pair, high followed by low
						int32_t low = -1;
						if (code < 0xdc00 && text._e - s >= 6 && s[0] == '\\' && s[1] == 'u')
							low = read_hex4(s + 2, text._e);

						if (low >= 0xdc00 && low < 0xe000)
						{
							code = 0x10000 + ((code - 0xd800) << 10) + (low - 0xdc00);
							s += 6;
						}
						else
						{
							code = 0xfffd; // replacement character
						}
					}
					append_utf8(dst, code);
				}
				break;

			default:
				dst.append(escape, s); // invalid, keep as it is
				break;
			}
		}
	}

	std::string Proxy::unescape(TextSpan text)
	{
		std::string r;
		unescape_into(text, r);
		return r;
	}

	bool Proxy::has_escapes() const
	{
		return _value._has_escapes;
	}

	bool Proxy::try_get(TextSpan& v) const
	{
		if (_value._t != e_string)
			return false;

		v = get_text();
		return true;
	}

	bool Proxy::try_get(std::string& v) const
	{
		if (_value._t != e_string)
			return false;

		TextSpan text = get_text();
		if (_value._has_escapes)
			unescape_into(text, v);
		else
			v.assign(text._b, text._e);
		return true;
	}

	bool Proxy::try_get(bool& v) const
	{
		if (_value._t != e_true && _value._t != e_false)
			return false;

		v = _value._t == e_true;
		return true;
	}

	bool Proxy::exists() const
	{
		return _value._t != e_missing;
	}

	bool Proxy::is_null() const
	{
		return _value._t == e_null;
	}

	bool Proxy::has_fraction() const
	{
		return _value._has_fraction;
	}

	bool Proxy::has_exponent() const
	{
		return _value._has_exponent;
	}

	bool Proxy::try_get_number_text(TextSpan& v) const
	{
		if (_value._t != e_int && _value._t != e_number)
			return false;

		v = get_text();
		return true;
	}

	template <typename T>
	static bool try_get_integer(const Proxy& p, T& v)
	{
		TextSpan text;
		return p.try_get_number_text(text) && text_to_integer(text, p.get_type() == e_int, v);
	}

	bool Proxy::try_get(int& v) const { return try_get_integer(*this, v); }
	bool Proxy::try_get(unsigned int& v) const { return try_get_integer(*this, v); }
	bool Proxy::try_get(long& v) const { return try_get_integer(*this, v); }
	bool Proxy::try_get(unsigned long& v) const { return try_get_integer(*this, v); }
	bool Proxy::try_get(long long& v) const { return try_get_integer(*this, v); }
	bool Proxy::try_get(unsigned long long& v) const { return try_get_integer(*this, v); }

	bool Proxy::try_get(double& v) const
	{
		TextSpan text;
		if (!try_get_number_text(text))
			return false;

		v = text_to_double(text);
		return true;
	}

	bool Proxy::try_get(float& v) const
	{
		double d;
		if (!try_get(d))
			return false;

		v = (float)d;
		return true;
	}

	int Proxy::size() const
	{
		return _value._e - _value._b;
	}

	TextSpan Proxy::get_key(int i) const
	{
		if (_value._t != e_object || i < 0 || i >= size())
			return TextSpan();

		const char* text = _parsed->_text._b;
		Key k = _parsed->_object_kvps[_value._b + i]._k;
		return { text + k._b, text + k._e };
	}

	Proxy Proxy::get_child(int i) const
	{
		if (i >= 0 && i < size())
		{
			if (_value._t == e_array)
				return Proxy(_parsed->_array_values[_value._b + i], _parsed);

			if (_value._t == e_object)
				return Proxy(_parsed->_object_kvps[_value._b + i]._v, _parsed);
		}

		return Proxy(Value(), _parsed);
	}

	// only compares length and text, compare the hash first (different keys can have the same hash)
	bool Proxy::keys_same(const HashedKey& a, const Key& b) const
	{
		int size = b._e - b._b;
		if (size != a._s)
			return false;

		const char* text_b = _parsed->_text._b + b._b;
		for (int i = 0; i < size; ++i)
		{
			if (a._b[i] != text_b[i])
				return false;
		}
		return true;
	}

	Proxy Proxy::get_child(HashedKey key) const
	{
		if (_value._t == e_object)
		{
			const KvP* kvps = _parsed->_object_kvps.data();
			const KvP* end = kvps + _value._e;
			for (const KvP* kvp = kvps + _value._b; kvp < end; ++kvp)
			{
				if (kvp->_k._h == key._h && keys_same(key, kvp->_k))
				{
					return Proxy(kvp->_v, _parsed);
				}
			}
		}

		return Proxy(Value(), _parsed);
	}

	Proxy Proxy::get_child(HashedKeyStripped key) const
	{
		if (_value._t == e_object)
		{
			const KvP* kvps = _parsed->_object_kvps.data();
			const KvP* end = kvps + _value._e;
			for (const KvP* kvp = kvps + _value._b; kvp < end; ++kvp)
			{
				const Key& k = kvp->_k;
				if (k._h == key._h && k._e - k._b == key._s)
				{
					return Proxy(kvp->_v, _parsed);
				}
			}
		}

		return Proxy(Value(), _parsed);
	}

	bool Reader::parse(const char* text, int text_length)
	{
		if (text_length < 0)
		{
			// calculate length if needed
			text_length = 0;
			while(text[text_length] != 0)
				++text_length;
		}

		// remove the previous result, but keep the memory
		_parsed._array_values.clear();
		_parsed._object_kvps.clear();

		// not empty if the previous text had an error
		_object_stack.clear();
		_array_stack.clear();

		// the vectors still grow if the guess is too small
		size_t object_kvps = 0;
		size_t array_values = 0;
		guess_sizes(text, text_length, object_kvps, array_values);
		_parsed._object_kvps.reserve(object_kvps);
		_parsed._array_values.reserve(array_values);

		// how much is needed here depends on the nesting, this is enough for most texts
		const size_t k_stack_size = 256;
		_object_stack.reserve(object_kvps < k_stack_size ? object_kvps : k_stack_size);
		_array_stack.reserve(array_values < k_stack_size ? array_values : k_stack_size);

		Parser parser(_object_stack, _array_stack);
		parser.parse({text, text + text_length}, &_parsed);

		_error = ParseError();
		if (!parser.has_error())
		{
			return true;
		}

		_error = make_error(parser._error, _parsed._text, parser._error_position);

		// do not leave a part of the text as the result
		_parsed._root = Value();
		return false;
	}

	ParseError Reader::get_error() const
	{
		return _error;
	}

	Proxy Reader::get_root()
	{
		return Proxy(_parsed._root, &_parsed);
	}

	// debug a parsed tree

	static void put(TextSpan text)
	{
		for (; text._b < text._e; ++text._b)
		{
			putchar(*text._b);
		}
	}

	void debug_print_tree(const Proxy& p)
	{
		switch (p.get_type())
		{
		case e_object:
		{
			puts("{");
			int len = p.size();
			for (int i = 0; i < len; ++i)
			{
				put(p.get_key(i));
				putchar(':');
				debug_print_tree(p.get_child(i));
			}
			puts("}");
		}
		break;

		case e_array:
		{
			puts("[");
			int len = p.size();
			for (int i = 0; i < len; ++i)
			{
				debug_print_tree(p.get_child(i));
			}
			puts("]");
		}
		break;

		case e_int:
		case e_number:
			put(p.get_type() == e_int ? "[int] " : "[number] ");
			put(p.debug_get_as_raw_string());
			putchar('\n');
			break;

		case e_string:
		{
			TextSpan text = p.debug_get_as_raw_string();
			std::string unescaped = Proxy::unescape(text);
			printf("[string] %s\n", unescaped.c_str());
		}
		break;

		case e_true:			printf("[bool] true\n");			break;
		case e_false:			printf("[bool] false\n");			break;
		case e_null:			printf("[null] null\n");			break;
		case e_missing:			printf("[missing]\n");			break;
		}
	}
}
