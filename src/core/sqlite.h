// A thin RAII wrapper over the SQLite C API, which the original code used
// through Python's sqlite3 module: same SQL text, same on-disk files.
#pragma once

#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

struct sqlite3;
struct sqlite3_stmt;

namespace search_core {

// Stands in for sqlite3.Error: callers catch it to keep going with an empty
// result, exactly like the Python try/except blocks did.
class SqliteError : public std::runtime_error
{
public:
    using std::runtime_error::runtime_error;
};

class Statement
{
public:
    Statement(sqlite3* database, std::string_view sql);
    ~Statement();
    Statement(const Statement&) = delete;
    Statement& operator=(const Statement&) = delete;
    Statement(Statement&& other) noexcept;
    Statement& operator=(Statement&& other) noexcept;

    // Bindings are 1-based, as in SQLite; SQL text uses '?' placeholders.
    void bind(int index, std::nullptr_t);
    void bind(int index, int64_t value);
    void bind(int index, double value);
    void bind(int index, std::string_view value);

    // Advances the statement; true when a row is available. Throws on error.
    bool step();
    // Rewinds for the next execution, keeping the bindings.
    void reset();

    int64_t column_int(int index) const;
    double column_double(int index) const;
    std::string column_text(int index) const;
    bool column_null(int index) const;

private:
    sqlite3_stmt* m_statement = nullptr;
};

class Database
{
public:
    // Opens (creating when needed) with a busy timeout in seconds.
    static Database open(const std::string& path, double timeout_seconds);
    // Opens an existing database read-only (avoids WAL write checks on reads).
    static Database open_readonly(const std::string& path, double timeout_seconds);
    ~Database();
    Database(const Database&) = delete;
    Database& operator=(const Database&) = delete;
    Database(Database&& other) noexcept;
    Database& operator=(Database&& other) noexcept;

    void exec(std::string_view sql);
    Statement prepare(std::string_view sql) { return Statement(m_handle, sql); }
    sqlite3* handle() const { return m_handle; }

private:
    Database() = default;
    sqlite3* m_handle = nullptr;
};

} // namespace search_core
