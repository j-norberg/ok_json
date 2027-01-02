#include "ok_json_reader.h"

#include <cmath>
#include <limits>
#include <vector>
#include <string>

// fixme utf8? (other encoding too?)
	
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
		k_power_table_size = 20,

		// objects and arrays are parsed recursively, limit the nesting to protect the stack
		k_max_parse_depth = 512
	};

	// larger exponents are clamped (more than the number of digits that fit in a text)
	const int64_t k_max_exponent = 10000000000;

	double k_power_table[k_power_table_size] = {
	1.0,
	10.0,
	100.0,
	1000.0,
	10000.0,
	100000.0,
	1000000.0,
	10000000.0,
	100000000.0,
	1000000000.0,
	10000000000.0,
	100000000000.0,
	1000000000000.0,
	10000000000000.0,
	100000000000000.0,
	1000000000000000.0,
	10000000000000000.0,
	100000000000000000.0,
	1000000000000000000.0,
	10000000000000000000.0,
	};

	bool calculate_line_col(TextSpan full_text, TextSpan read, int& line, int& col)
	{
		const char* s = read._b;

		// find line, col
		col = 1;
		line = 1;
		while (s > full_text._b)
		{
			--s;
			if (*s == '\n')
			{
				++line;
				break;
			}
			++col;
		}

		while (s > full_text._b)
		{
			--s;
			if (*s == '\n')
				++line;
		}

		return true;
	}

	void line_and_col_to_string(TextSpan full_text, TextSpan read, std::string& dst, const char* desc)
	{
		int line = 0;
		int col = 0;
		calculate_line_col(full_text, read, line, col);
		dst = "line: ";
		dst += std::to_string(line);
		dst += ", col: ";
		dst += std::to_string(col);
		dst += " desc: ";
		dst += desc;
	}

	bool is_ws(char c)
	{
		// fixme be more diligent with bad data
		// like non-text input?
		switch (c)
		{
		case ' ':
		case '\t':
		case '\n':
		case '\r':
		case '\f':
			return true;
		}
		return false;
	}

	// guess how many object- and array-values there are, to allocate the vectors only once for most texts
	// only looks at a few samples spread over the text, so the cost does not depend on the size
	void guess_sizes(const char* text, int text_length, size_t& object_kvps, size_t& array_values)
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

	struct Parser
	{
		TextSpan _read; // read from here

		Parsed* _dest = nullptr;

		int _parse_depth = 0;

		// children of all objects and arrays that are still being parsed (innermost last)
		// shared, to avoid allocating for every object and array (owned by the reader, to reuse the memory)
		std::vector<KvP>& _object_stack;
		std::vector<Value>& _array_stack;

		// error into
		bool _error = false;
		std::string _error_description;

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
					if (_error)
						break;
				}
				else
				{
					break;
				}
			}
		}

		// loop until "
		// returns true if there are escape codes
		bool skip_string()
		{
			bool has_escapes = false;
			for (; _read._b < _read._e; ++_read._b)
			{
				char v = *_read._b;
				if (v == '\"')
					break;

				// skip the escaped character too, it could be a " or a backslash
				if (v == '\\')
				{
					has_escapes = true;
					if (_read._b + 1 < _read._e)
						++_read._b;
				}
			}
			return has_escapes;
		}

		// same as skip_string but also calculate hash
		// loop until "
		uint32_t skip_key()
		{
			uint32_t h = k_fnv1a_offset_basis;

			for (; _read._b < _read._e; ++_read._b)
			{
				char v = *_read._b;
				if (v == '\"')
					break;

				h = fnv1a(h, v);

				// include the escaped character too, it could be a " or a backslash
				if (v == '\\' && _read._b + 1 < _read._e)
				{
					++_read._b;
					v = *_read._b;
					h = fnv1a(h, v);
				}
			}

			return h;
		}

		double accept_fraction()
		{
			double weight = 1;
			double v = 0;
			for (; _read._b < _read._e; ++_read._b)
			{
				char c = *_read._b;
				switch (c)
				{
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
					// ignore digits that are too small to matter, before weight becomes inf
					if (weight < 1e300)
					{
						weight *= 10;
						v *= 10;
						v += (c - '0');
					}
					break;
				default:
					return v / weight;
				}
			}
			return v / weight;
		}

		static bool is_digit(char c)
		{
			return c >= '0' && c <= '9';
		}

		// returns false (and sets error) if there is no digit here
		bool expect_digit(const char* description)
		{
			if (_read._b < _read._e && is_digit(*_read._b))
				return true;

			set_error(description);
			return false;
		}

		// loop until not inside number
		int64_t accept_digits()
		{
			// this many digits always fit
			const int k_safe_digits = 18;
			const char* safe_end = _read._e - _read._b > k_safe_digits ? _read._b + k_safe_digits : _read._e;

			int64_t v = 0;
			for (; _read._b < safe_end && is_digit(*_read._b); ++_read._b)
				v = v * 10 + (*_read._b - '0');
			return v;
		}

		// continue after accept_digits, for long numbers
		// returns how many digits that did not fit, the number is then: v * 10^result
		int64_t accept_more_digits(int64_t& v)
		{
			const int64_t k_max = std::numeric_limits<int64_t>::max();
			int64_t dropped_digits = 0;
			for (; _read._b < _read._e && is_digit(*_read._b); ++_read._b)
			{
				int digit = *_read._b - '0';
				if (dropped_digits == 0 && v <= (k_max - digit) / 10)
					v = v * 10 + digit;
				else
					++dropped_digits;
			}
			return dropped_digits;
		}

		// same as accept_digits but clamps, so that the result never overflows
		int64_t accept_exponent_digits()
		{
			int64_t v = 0;

			for (; _read._b < _read._e; ++_read._b)
			{
				char c = *_read._b;
				if (c < '0' || c > '9')
					break;

				v = v * 10 + (c - '0');
				if (v > k_max_exponent)
					v = k_max_exponent;
			}
			return v;
		}

		// only keeps the first error, anything after that is just a consequence of it
		void set_error(const char* description)
		{
			if (_error)
				return;

			_error = true;
			line_and_col_to_string(_dest->_text, _read, _error_description, description);
		}

		// returns false (and sets error) if nested too deep
		bool enter_container()
		{
			if (_parse_depth >= k_max_parse_depth)
			{
				set_error("nested too deep");
				return false;
			}

			++_parse_depth;
			return true;
		}

		Key parse_key()
		{
			// ensure "
			if (!accept('\"'))
			{
				set_error("key needs to start with \"");
				return { -1, -1, 0 };
			}

			// set start
			int key_start = (int)(_read._b - _dest->_text._b);

			// loop until "
			uint32_t key_hash = skip_key();
			if (!accept('\"'))
			{
				set_error("key needs to end with \"");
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
				return { e_null, -1, -1, false, 0 };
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
				if (_error)
				{
					return { e_null, -1, -1, false, 0 };
				}

				skip_ws();
				if (!accept(':'))
				{
					set_error("need \":\" after key");
					return { e_null, -1, -1, false, 0 };
				}

				// expect :
				Value v = parse_value();
				if (_error)
				{
					return { e_null, -1, -1, false, 0 };
				}

				KvP kvp{k,v};
				_object_stack.push_back(kvp);

				skip_ws();
				if (accept('}'))
					break;

				if (!accept(','))
				{
					set_error("need \",\" between key-values");
					return { e_null, -1, -1, false, 0 }; // null-value is error...
				};
			}

			// move kvps from stack to "parsed"
			int object_begin = (int)_dest->_object_kvps.size();
			_dest->_object_kvps.insert(_dest->_object_kvps.end(), _object_stack.begin() + stack_begin, _object_stack.end());
			int object_end = (int)_dest->_object_kvps.size();
			_object_stack.erase(_object_stack.begin() + stack_begin, _object_stack.end());

			--_parse_depth;

			// return the value
			return { e_object, object_begin, object_end, false, 0 }; // null-value is error...
		}

		
		Value parse_array()
		{
			if (!enter_container())
			{
				return { e_null, -1, -1, false, 0 };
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
				if (_error)
				{
					return { e_null, -1, -1, false, 0 };
				}

				_array_stack.push_back(v);

				skip_ws();

				// last element?
				if (accept(']'))
					break;

				if (!accept(','))
				{
					set_error("need \",\" between values");
					return { e_null, -1, -1, false, 0 }; // null-value is error...
				}
			}

			// move values from stack to "parsed"
			int array_begin = (int)_dest->_array_values.size();
			_dest->_array_values.insert(_dest->_array_values.end(), _array_stack.begin() + stack_begin, _array_stack.end());
			int array_end = (int)_dest->_array_values.size();
			_array_stack.erase(_array_stack.begin() + stack_begin, _array_stack.end());

			--_parse_depth;

			// return the value
			return { e_array, array_begin, array_end, false, 0 }; // null-value is error...
		}

		void skip_comment()
		{
			// skip past '/'
			++_read._b;

			if (!accept('/'))
			{
				set_error("comment starts with //");
				return;
			}

			// find newline
			for (; _read._b < _read._e; ++_read._b)
			{
				int v = *_read._b;
				if ( v == '\n' || v == '\r' )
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
			if (!accept('\"'))
			{
				set_error("string needs to end with \"");
				return { e_null, -1, -1, false, 0 };
			}

			// set end
			int string_end = (int)(_read._b - 1 - _dest->_text._b);

			return { e_string, string_start, string_end, has_escapes, 0 };
		}

		Value parse_true()
		{
			// skip past 't'
			++_read._b;

			if (!accept_literal("rue", 3))
			{
				set_error("invalid value, expecting \"true\"");
				return { e_null, -1, -1, false, 0 };
			}

			int true_end = (int)(_read._b - _dest->_text._b);
			return { e_true, true_end - 4, true_end, false, 0 };
		}

		Value parse_false()
		{
			// skip past 'f'
			++_read._b;

			if (!accept_literal("alse", 4))
			{
				set_error("invalid value, expecting \"false\"");
				return { e_null, -1, -1, false, 0 };
			}

			int false_end = (int)(_read._b - _dest->_text._b);
			return { e_false, false_end - 5, false_end, false, 0 };
		}

		// accept all of the characters or none of them
		bool accept_literal(const char* literal, int length)
		{
			if (_read._e - _read._b < length)
				return false;

			for (int i = 0; i < length; ++i)
			{
				if (_read._b[i] != literal[i])
					return false;
			}

			_read._b += length;
			return true;
		}

		inline bool accept(char v1, char v2)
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

		inline bool accept(char v)
		{
			bool r = _read._b < _read._e && *_read._b == v;
			if (r)
			{
				++_read._b;
			}
			return r;
		}

		Value parse_number()
		{
			int number_start = (int)(_read._b - _dest->_text._b);

			Type number_type = e_int; // a convenience...
			int64_t whole = 0;
			int64_t dropped_digits = 0;
			double fraction = 0;

			bool flip_sign = accept('-');
			bool leading_zero = accept('0');
			if (!leading_zero)
			{
				if (!expect_digit("number needs a digit after -"))
					return { e_null, -1, -1, false, 0 };

				// digits until 
				whole = accept_digits();
				if (_read._b < _read._e && is_digit(*_read._b))
					dropped_digits = accept_more_digits(whole);
			}

			bool has_fraction = accept('.');
			if (has_fraction)
			{
				// fixme this could be better if we did the exponent-shifting while parsing these (since it could end up as a large number)
				// digits
				if (!expect_digit("number needs a digit after ."))
					return { e_null, -1, -1, false, 0 };

				fraction = accept_fraction();
				if (fraction != 0.0)
				{
					number_type = e_number;
				}
			}

			double v = (double)whole;
			if (dropped_digits == 0) // otherwise the fraction is too small to matter
				v += fraction;

			int64_t exponent = 0;
			bool has_exponent = accept('e','E');
			if (has_exponent)
			{
				// +/-
				bool flip_exponent_sign = accept('-');
				if (!flip_exponent_sign)
				{
					accept('+'); // optional, makes no difference
				}

				// digits again
				if (!expect_digit("number needs a digit in the exponent"))
					return { e_null, -1, -1, false, 0 };

				exponent = accept_exponent_digits();
				if (exponent >= k_power_table_size || (flip_exponent_sign && exponent != 0))
				{
					number_type = e_number;
				}

				if (flip_exponent_sign)
				{
					exponent = -exponent;
				}
			}

			// scale once, a long number with a negative exponent could overflow in between otherwise
			exponent += dropped_digits;
			if (exponent != 0 && v != 0.0) // the power can be inf, and 0 * inf is nan
			{
				int64_t size = exponent < 0 ? -exponent : exponent;
				double mul = size < k_power_table_size ? k_power_table[size] : pow(10.0, (double)size);
				if (exponent < 0)
					v /= mul;
				else
					v *= mul;
			}

			if (flip_sign)
			{
				v = -v;
			}

			int number_end = (int)(_read._b - _dest->_text._b);
			return { number_type, number_start, number_end, false, v };
		}

		Value parse_null()
		{
			// skip past 'n'
			++_read._b;

			if (!accept_literal("ull", 3))
			{
				set_error("invalid value, expecting \"null\"");
				return { e_null, -1, -1, false, 0 };
			}

			int null_end = (int)(_read._b - _dest->_text._b);
			return { e_null, null_end - 4, null_end, false, 0 };
		}

		Value parse_value()
		{
			skip_ws();

			// find non-ws (0 is not a valid value, so end of text ends up as an error below)
			switch (_read._b < _read._e ? *_read._b : 0)
			{
			case '{': return parse_object();
			case '[': return parse_array();
			case 't': return parse_true();
			case 'f': return parse_false();
			case 'n': return parse_null();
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

			// error
			// expecting a value got "character"
			set_error("expecting value");
			return { e_null, -1, -1, false, 0 }; // null-value is error...
		}

		// can scan and count the numbers of { and } to guess the sizes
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
				set_error("expecting EOF");
			}
		}
	};
}



namespace OkJsonReader
{
	const TextSpan k_array_str("array can not be viewed as string");
	const TextSpan k_object_str("object can not be viewed as string");
	const TextSpan k_null_str("null can not be viewed as string");

	using namespace OkJsonReader_Private;

	HashedKeyStripped HashedKeyStripped::from_string(const char* text)
	{
		int i = 0;
		uint32_t h = k_fnv1a_offset_basis;

		for (; ; ++i)
		{
			char v = text[i];
			if (v == 0)
				break;

			h = fnv1a(h, v);
		}

		HashedKeyStripped ret;
		ret._s = i;
		ret._h = h;
		return ret;
	}

	HashedKey::HashedKey(const char* text)
	{
		_b = text;
		
		int i = 0;
		uint32_t h = k_fnv1a_offset_basis;

		for (; ; ++i)
		{
			char v = text[i];
			if (v == 0)
				break;

			h = fnv1a(h, v);
		}

		_s = i;
		_h = h;
	};

//	static std::string unescape(TextSpan text); // applies escape-codes

	// Value Proxy
	Proxy::Proxy(Value value, const Parsed* parsed)
		: _value(value)
		, _parsed(parsed)
	{
	};

	Type Proxy::debug_get_type() const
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
		default:break;
		}

		const char* text = _parsed->_text._b;
		return TextSpan( text + _value._b, text + _value._e );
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

	// simplest getters (valid)
	bool Proxy::try_get(TextSpan& v) const
	{
		switch (_value._t)
		{
		case e_string:
			{
			const char* text = _parsed->_text._b;
			v._b = text + _value._b;
			v._e = text + _value._e;
			}
			return true;
		
		default: break;
		}

		return false;
	}

	bool Proxy::try_get(std::string& v) const
	{
		switch (_value._t)
		{
		case e_string:
			{
			const char* text = _parsed->_text._b;
			if (_value._has_escapes)
				unescape_into({ text + _value._b, text + _value._e }, v);
			else
				v.assign(text + _value._b, text + _value._e);
			}
			return true;

		default:break;
		}

		return false;
	}

	bool Proxy::try_get(bool& v) const
	{
		switch (_value._t)
		{
		case e_true:
			v = true;
			return true;

		case e_false:
			v = false;
			return true;

		default:break;
		}

		// fixme consider auto convert int to bool?
		return false;
	}

	bool Proxy::try_get(int& v) const
	{
		if (_value._t != e_int && _value._t != e_number)
		{
			// fixme consider auto convert bool to int?
			return false;
		}

		// has to fit, after removing the fraction (also false for inf)
		double whole = std::trunc(_value._number);
		if (!(whole >= std::numeric_limits<int>::min() && whole <= std::numeric_limits<int>::max()))
			return false;

		if (_value._t == e_number)
			puts("warning truncating number into int"); // maybe settings for runtime-warnings?

		v = (int)whole;
		return true;
	}

	bool Proxy::try_get(double& v) const
	{
		switch (_value._t)
		{
		case e_int:
		case e_number:
			v = _value._number;
			return true;

		default:break;
		}

		return false;
	}

	bool Proxy::try_get(float& v) const
	{
		switch (_value._t)
		{
		case e_int:
		case e_number:
			v = (float)_value._number;
			return true;

		default:break;
		}

		return false;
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
		switch (_value._t)
		{
		case e_array:
			if (i >= 0 && i < size())
			{
				Value v = _parsed->_array_values[_value._b + i];
				return Proxy(v, _parsed);
			}
			break;

		case e_object:
			if (i >= 0 && i < size())
			{
				Value v = _parsed->_object_kvps[_value._b + i]._v;
				return Proxy(v, _parsed);
			}
			break;

		default:break;
		}

		// only supported by array and object
		return Proxy({ e_null, -1, -1, false, 0 }, _parsed);
	}

	bool Proxy::keys_same(const HashedKey& a, Key b) const
	{
		// hash
		if (a._h != b._h)
			return false;

		// length
		int b_len = b._e - b._b;
		if (b_len != a._s)
			return false;

		// loop
		// if both hash and length match do we even care about the full loop here?
		int lim = b_len;
		const char* text_a = a._b;
		const char* text_b = _parsed->_text._b + b._b;
		for (int i = 0; i < lim; ++i)
		{
			if (text_a[i] != text_b[i])
				return false;
		}
		return true;
	}

	Proxy Proxy::get_child(HashedKey key) const
	{
		if (_value._t == e_object)
		{
			// compare all (hash-first)
			int lim = _value._e;
			for (int i = _value._b; i < lim; ++i)
			{
				const KvP& kvp = _parsed->_object_kvps[i];
				if (keys_same(key, kvp._k))
				{
					return Proxy(kvp._v, _parsed);
				}
			}
		}

		// if issue return empty proxy
		return Proxy({ e_null, -1, -1, false, 0 }, _parsed);
	}

	Proxy Proxy::get_child(HashedKeyStripped key) const
	{
		if (_value._t == e_object)
		{
			// compare all only hash+length
			int lim = _value._e;
			for (int i = _value._b; i < lim; ++i)
			{
				const KvP& kvp = _parsed->_object_kvps[i];
				const Key& k = kvp._k;
				if (key._h != k._h)
					continue;

				if (key._s != (k._e-k._b))
					continue;

				return Proxy(kvp._v, _parsed);
			}
		}

		// if issue return empty proxy
		return Proxy({ e_null, -1, -1, false, 0 }, _parsed);
	}





	bool Reader::parse(const char* text, int text_length, std::string* put_error_here)
	{
		// if verbose, stats do timings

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

		// check error
		if (!parser._error)
		{
			return true;
		}

		if (put_error_here != nullptr)
			*put_error_here = parser._error_description;
		else
			puts(parser._error_description.c_str());

		return false;
	}

	Proxy Reader::get_root()
	{
		return Proxy(_parsed._root, &_parsed);
	}










	// debug a parsed tree


	void put(TextSpan text)
	{
		for (; text._b < text._e; ++text._b)
		{
			putchar(*text._b);
		}
	}

	void print_tree_recursive(const Proxy& p, int indent)
	{
		// indent here
		switch (p.debug_get_type())
		{
		case e_object:
		{
			puts("{");
			int len = p.size();
			for (int i = 0; i < len; ++i)
			{
				put(p.get_key(i));
				putchar(':');
				print_tree_recursive(p.get_child(i), ++indent);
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
				print_tree_recursive(p.get_child(i), ++indent);
			}
			puts("]");
		}
		break;

		case e_int:
			double inum; // can be larger than int
			p.try_get(inum);
			printf("[int] %.0f\n", inum);
			break;

		case e_number:
			double num;
			p.try_get(num);
			printf("[number] %f\n", num);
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

		default:
			printf("raw text: ");
			put(p.debug_get_as_raw_string());
			putchar('\n');
		}
	}

	void debug_print_tree(const Proxy& p)
	{
		print_tree_recursive(p, 0);
	}


}


