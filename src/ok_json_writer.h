// ok_json 0.3.0, https://github.com/j-norberg/ok_json
#ifndef OK_JSON_WRITER_H
#define OK_JSON_WRITER_H

#include <vector>
#include <string>

namespace OkJsonWriter
{
	enum Type
	{
		e_object,
		e_array,
	};

	struct Proxy;
	struct WriterHelper;

	// this is user-facing
	struct Writer
	{
		std::vector<char> _dest;

		// true if anything was skipped because it was added in the wrong place (see Proxy)
		bool has_error() const
		{
			return _error;
		}

	private:
		struct Container
		{
			Proxy* _proxy; // to keep track of what proxy pushed this entry
			Type _type;
			int _size; // how many entries are added to this container
		};

		std::vector<Container> _stack;
		bool _error = false;
		friend WriterHelper;
	};

	// the proxy is either an array or an object
	struct Proxy
	{
		// key == nullptr is adding only a value, only valid for array (and for the outermost container)
		// values in an object always need a key

		// Anything added in the wrong place is skipped, and sets has_error on the writer:
		// - missing key in an object, or a key in an array
		// - adding to a proxy while a container inside of it is still open

		// Add container, inside the innermost container that is still open
		Proxy(Writer& writer, Type type, const char* key = nullptr);
		~Proxy();

		// can be moved (for example returned from a function), nothing can be added to the old one after that
		Proxy(Proxy&& other) noexcept;
		Proxy(const Proxy&) = delete;
		Proxy& operator=(const Proxy&) = delete;

		// Add scalar, returns false if it was skipped
		bool add( const std::string&	value, const char* key = nullptr);
		bool add( const char*			value, const char* key = nullptr); // nullptr is written as null
		bool add( double				value, const char* key = nullptr);
		bool add( int					value, const char* key = nullptr);
		bool add( unsigned int			value, const char* key = nullptr);
		bool add( long					value, const char* key = nullptr);
		bool add( unsigned long			value, const char* key = nullptr);
		bool add( long long				value, const char* key = nullptr);
		bool add( unsigned long long	value, const char* key = nullptr);
		bool add( bool					value, const char* key = nullptr);

	private:
		Writer& _writer;
	};
}

#endif // OK_JSON_WRITER_H
