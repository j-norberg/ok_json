// ok_json 0.3.0, https://github.com/j-norberg/ok_json
#include "ok_json_writer.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace OkJsonWriter
{
	//////////////////////////////////////////////
	struct WriterHelper
	{
		// call before adding a value, adds comma and key
		// p is the proxy to add to, or null to add to the innermost open container
		// returns false (and adds nothing) if a value is not allowed here
		static bool begin_value(Writer& w, const Proxy* p, const char* key)
		{
			bool ok;
			if (w._stack.empty())
			{
				// only a container without key can be outermost, and not directly after another one
				bool after_container = !w._dest.empty() && (w._dest.back() == '}' || w._dest.back() == ']');
				ok = p == nullptr && key == nullptr && !after_container;
			}
			else
			{
				const auto& c = w._stack.back();
				bool needs_key = c._type == e_object;
				ok = (p == nullptr || p == c._proxy) && (key != nullptr) == needs_key;
			}

			if (!ok)
			{
				w._error = true;
				return false;
			}

			if (!w._stack.empty())
			{
				auto& c = w._stack.back();
				if (c._size != 0)
				{
					w._dest.push_back(','); // comma needed
				}
				++c._size;
			}

			if (key != nullptr)
			{
				add_key(w, key);
			}
			return true;
		}

		static void add_string(Writer& w, const char* str)
		{
			w._dest.insert(w._dest.end(), str, str + strlen(str));
		}

		// adds quotes and applies escape codes
		static void add_quoted(Writer& w, const char* str, size_t length)
		{
			w._dest.push_back('\"');
			for (size_t i = 0; i < length; ++i)
			{
				char c = str[i];
				switch (c)
				{
				case '\"': add_string(w, "\\\""); break;
				case '\\': add_string(w, "\\\\"); break;
				case '\b': add_string(w, "\\b"); break;
				case '\f': add_string(w, "\\f"); break;
				case '\n': add_string(w, "\\n"); break;
				case '\r': add_string(w, "\\r"); break;
				case '\t': add_string(w, "\\t"); break;

				default:
					if ((unsigned char)c < 0x20)
					{
						// other control characters
						char buf[8];
						snprintf(buf, sizeof(buf), "\\u%04x", (unsigned)c);
						add_string(w, buf);
					}
					else
					{
						w._dest.push_back(c); // utf8 is kept as it is
					}
					break;
				}
			}
			w._dest.push_back('\"');
		}

		static void add_number(Writer& w, double v)
		{
			if (!std::isfinite(v))
			{
				add_string(w, "null"); // json has no nan or inf
				return;
			}

			// use the fewest digits that read back as the same double (17 is always enough)
			const int k_bufs = 64;
			char buf[k_bufs];
			for (int digits = 15; digits <= 17; ++digits)
			{
				snprintf(buf, k_bufs, "%.*g", digits, v);
				if (strtod(buf, nullptr) == v)
					break;
			}

			// the decimal point depends on the locale (and can be several bytes), json needs '.'
			bool in_point = false;
			for (const char* c = buf; *c != 0; ++c)
			{
				bool is_point = strchr("0123456789+-e", *c) == nullptr;
				if (!is_point)
					w._dest.push_back(*c);
				else if (!in_point)
					w._dest.push_back('.');
				in_point = is_point;
			}
		}

		static void add_integer(Writer& w, unsigned long long v, bool negative = false)
		{
			// from the last digit to the first
			char buf[32];
			char* end = buf + sizeof(buf);
			char* b = end;
			do
			{
				*--b = (char)('0' + v % 10);
				v /= 10;
			} while (v != 0);

			if (negative)
				*--b = '-';
			w._dest.insert(w._dest.end(), b, end);
		}

		static void add_integer(Writer& w, long long v)
		{
			// the smallest value has no positive value of the same type
			const unsigned long long size = (unsigned long long)v;
			add_integer(w, v < 0 ? 0 - size : size, v < 0);
		}

		static void add_key(Writer& w, const char* key)
		{
			add_quoted(w, key, strlen(key));
			w._dest.push_back(':');
		}

		static void push_to_stack(Writer& w, Proxy* p, Type type)
		{
			w._dest.push_back( type == e_object ? '{' : '[' );
			w._stack.push_back({ p, type, 0 });
		}

		// the container now belongs to another proxy (if it is still open)
		static void move_container(Writer& w, const Proxy* from, Proxy* to)
		{
			for (auto& c : w._stack)
			{
				if (c._proxy == from)
					c._proxy = to;
			}
		}

		static void pop_stack(Writer& w, const Proxy* p)
		{
			size_t i = w._stack.size();
			while (i > 0 && w._stack[i - 1]._proxy != p)
				--i;

			if (i == 0)
			{
				// this proxy was skipped, or is already closed
				return;
			}

			if (i != w._stack.size())
			{
				// containers inside of this one are still open, close them too
				w._error = true;
			}

			while (w._stack.size() >= i)
			{
				w._dest.push_back(w._stack.back()._type == e_object ? '}' : ']');
				w._stack.pop_back();
			}
		}
	};

	//////////////////////////////////////////////
	Proxy::Proxy(Writer& writer, Type type, const char* key)
		:_writer(writer)
	{
		if (WriterHelper::begin_value(writer, nullptr, key))
		{
			WriterHelper::push_to_stack(writer, this, type);
		}
	}

	Proxy::Proxy(Proxy&& other) noexcept
		:_writer(other._writer)
	{
		WriterHelper::move_container(_writer, &other, this);
	}

	Proxy::~Proxy()
	{
		WriterHelper::pop_stack(_writer, this);
	}

	bool Proxy::add(const std::string& value, const char* key)
	{
		bool ok = WriterHelper::begin_value(_writer, this, key);
		if (ok)
			WriterHelper::add_quoted(_writer, value.data(), value.size());
		return ok;
	}

	bool Proxy::add(const char* value, const char* key)
	{
		if (!WriterHelper::begin_value(_writer, this, key))
			return false;

		if (value == nullptr)
			WriterHelper::add_string(_writer, "null");
		else
			WriterHelper::add_quoted(_writer, value, strlen(value));
		return true;
	}

	bool Proxy::add(double value, const char* key)
	{
		bool ok = WriterHelper::begin_value(_writer, this, key);
		if (ok)
			WriterHelper::add_number(_writer, value);
		return ok;
	}

	bool Proxy::add(int value, const char* key)
	{
		return add((long long)value, key);
	}

	bool Proxy::add(unsigned int value, const char* key)
	{
		return add((unsigned long long)value, key);
	}

	bool Proxy::add(long value, const char* key)
	{
		return add((long long)value, key);
	}

	bool Proxy::add(unsigned long value, const char* key)
	{
		return add((unsigned long long)value, key);
	}

	bool Proxy::add(long long value, const char* key)
	{
		bool ok = WriterHelper::begin_value(_writer, this, key);
		if (ok)
			WriterHelper::add_integer(_writer, value);
		return ok;
	}

	bool Proxy::add(unsigned long long value, const char* key)
	{
		bool ok = WriterHelper::begin_value(_writer, this, key);
		if (ok)
			WriterHelper::add_integer(_writer, value);
		return ok;
	}

	bool Proxy::add(bool value, const char* key)
	{
		bool ok = WriterHelper::begin_value(_writer, this, key);
		if (ok)
			WriterHelper::add_string(_writer, value ? "true" : "false");
		return ok;
	}
}
