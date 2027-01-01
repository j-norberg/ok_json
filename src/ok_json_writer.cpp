#include "ok_json_writer.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>


namespace OkJsonWriter
{
	//////////////////////////////////////////////
	struct WriterHelper
	{
		static void add_comma_if_needed(Writer& w, Proxy* p)
		{
			if (w._stack.empty())
			{
				// never needed for root
				return;
			}

			auto& b = w._stack.back();

			// if p == null, we are pushing to back
			if (p != nullptr)
			{
				if (b._proxy != p)
				{
					// not on top!
					// error
					return;
				}
			}

			if (b._size != 0)
			{
				w._dest.push_back(','); // comma needed
			}

			// add here
			++b._size;
		}

		static void add_string(Writer& w, const char* str)
		{
			for (;;)
			{
				int v = *str;
				if (v == 0)
				{
					break;
				}

				w._dest.push_back(v);
				++str;
			}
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

		static void add_int(Writer& w, int v)
		{
			const int k_bufs = 64;
			char buf[k_bufs];
			snprintf(buf, k_bufs, "%d", v);
			add_string(w, buf);
		}

		static void add_key(Writer& w, const char* key)
		{
			add_quoted(w, key, strlen(key));
			w._dest.push_back(':');
		}

		static void push_to_stack(Writer& w, Proxy* p)
		{
			w._dest.push_back( p->_type == e_object ? '{' : '[' );

			Writer::Container c(p);
			w._stack.push_back(c);
		}

		static void pop_stack(Writer& w, Proxy* p)
		{
			if (w._stack.empty())
			{
				// never needed for root
				return;
			}

			auto& b = w._stack.back();
			if (b._proxy != p)
			{
				// not on top!
				// error
				return;
			}

			w._dest.push_back(p->_type == e_object ? '}' : ']');
			w._stack.pop_back();
		}


	};


	//////////////////////////////////////////////
	Writer::Writer()
	{
		// write a comment
		WriterHelper::add_string(*this, "// ok_json 0.2\n");
	}

	//////////////////////////////////////////////
	Writer::Container::Container(Proxy* p)
		:_proxy(p)
		,_size(0)
	{
	}

	//////////////////////////////////////////////
	Proxy::Proxy(Writer& writer, Type type, const char* key)
		:_type(type)
		,_writer(writer)
	{
		WriterHelper::add_comma_if_needed(writer, nullptr);

		if (key != nullptr)
		{
			WriterHelper::add_key(writer, key);
		}

		WriterHelper::push_to_stack(writer, this);
	}

	Proxy::~Proxy()
	{
		WriterHelper::pop_stack(_writer, this);
	}

	// fixme kvp common

	void Proxy::add_common(const char* key)
	{
		WriterHelper::add_comma_if_needed(_writer, this);

		// ensure type is object
		if (key != nullptr)
		{
			if (_type != e_object)
			{
				puts("Proxy::add_kvp _type != e_object");
				return;
			}
			WriterHelper::add_key(_writer, key);
		}
		else
		{
			if (_type != e_array)
			{
				puts("Proxy::add_kvp _type != e_array");
				return;
			}
		}

	}

	void Proxy::add(const std::string& value, const char* key)
	{
		add_common(key);
		WriterHelper::add_quoted(_writer, value.data(), value.size());
	}

	void Proxy::add(const char* value, const char* key)
	{
		add_common(key);
		WriterHelper::add_quoted(_writer, value, strlen(value));
	}

	void Proxy::add(double value, const char* key)
	{
		add_common(key);
		WriterHelper::add_number(_writer, value);
	}

	void Proxy::add(int value, const char* key)
	{
		add_common(key);
		WriterHelper::add_int(_writer, value);
	}

	void Proxy::add(bool value, const char* key)
	{
		add_common(key);
		WriterHelper::add_string(_writer, value ? "true" : "false");
	}


};


