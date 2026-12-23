#include "sqlite.h"

#include "platform.h"

#include <sqlite3.h>

#include <fcntl.h>
#include <unistd.h>

namespace search_core {

Statement::Statement(sqlite3* database, std::string_view sql)
{
    if (sqlite3_prepare_v2(database, sql.data(), static_cast<int>(sql.size()), &m_statement, nullptr) != SQLITE_OK)
        throw SqliteError(sqlite3_errmsg(database));
}

Statement::~Statement()
{
    if (m_statement)
        sqlite3_finalize(m_statement);
}

Statement::Statement(Statement&& other) noexcept
    : m_statement(other.m_statement)
{
    other.m_statement = nullptr;
}

Statement& Statement::operator=(Statement&& other) noexcept
{
    if (this != &other) {
        if (m_statement)
            sqlite3_finalize(m_statement);
        m_statement = other.m_statement;
        other.m_statement = nullptr;
    }
    return *this;
}

void Statement::bind(int index, std::nullptr_t)
{
    sqlite3_bind_null(m_statement, index);
}

void Statement::bind(int index, int64_t value)
{
    sqlite3_bind_int64(m_statement, index, value);
}

void Statement::bind(int index, double value)
{
    sqlite3_bind_double(m_statement, index, value);
}

void Statement::bind(int index, std::string_view value)
{
    sqlite3_bind_text(m_statement, index, value.data(), static_cast<int>(value.size()), SQLITE_TRANSIENT);
}

bool Statement::step()
{
    const int result = sqlite3_step(m_statement);
    if (result == SQLITE_ROW)
        return true;
    if (result == SQLITE_DONE)
        return false;
    throw SqliteError(sqlite3_errmsg(sqlite3_db_handle(m_statement)));
}

void Statement::reset()
{
    sqlite3_reset(m_statement);
}

int64_t Statement::column_int(int index) const
{
    return sqlite3_column_int64(m_statement, index);
}

double Statement::column_double(int index) const
{
    return sqlite3_column_double(m_statement, index);
}

std::string Statement::column_text(int index) const
{
    const unsigned char* text = sqlite3_column_text(m_statement, index);
    const int size = sqlite3_column_bytes(m_statement, index);
    return text ? std::string(reinterpret_cast<const char*>(text), static_cast<size_t>(size)) : std::string();
}

bool Statement::column_null(int index) const
{
    return sqlite3_column_type(m_statement, index) == SQLITE_NULL;
}

Database Database::open(const std::string& path, double timeout_seconds)
{
    // SQLite gives the -wal and -shm files the permissions of the database.
    // Only a new file is opened here: closing a second descriptor of a database
    // in use would drop the locks of this process.
    const int created = ::open(path.c_str(), O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (created >= 0)
        ::close(created);
    else
        make_file_private(path);
    Database database;
    if (sqlite3_open_v2(path.c_str(), &database.m_handle, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, nullptr) != SQLITE_OK) {
        const std::string message = database.m_handle ? sqlite3_errmsg(database.m_handle) : "cannot open database";
        if (database.m_handle)
            sqlite3_close(database.m_handle);
        database.m_handle = nullptr;
        throw SqliteError(message);
    }
    sqlite3_busy_timeout(database.m_handle, static_cast<int>(timeout_seconds * 1000));
    return database;
}

Database Database::open_readonly(const std::string& path, double timeout_seconds)
{
    Database database;
    if (sqlite3_open_v2(path.c_str(), &database.m_handle, SQLITE_OPEN_READONLY, nullptr) != SQLITE_OK) {
        const std::string message = database.m_handle ? sqlite3_errmsg(database.m_handle) : "cannot open database";
        if (database.m_handle)
            sqlite3_close(database.m_handle);
        database.m_handle = nullptr;
        throw SqliteError(message);
    }
    sqlite3_busy_timeout(database.m_handle, static_cast<int>(timeout_seconds * 1000));
    return database;
}

Database::~Database()
{
    if (m_handle)
        sqlite3_close(m_handle);
}

Database::Database(Database&& other) noexcept
    : m_handle(other.m_handle)
{
    other.m_handle = nullptr;
}

Database& Database::operator=(Database&& other) noexcept
{
    if (this != &other) {
        if (m_handle)
            sqlite3_close(m_handle);
        m_handle = other.m_handle;
        other.m_handle = nullptr;
    }
    return *this;
}

void Database::exec(std::string_view sql)
{
    char* message = nullptr;
    if (sqlite3_exec(m_handle, std::string(sql).c_str(), nullptr, nullptr, &message) != SQLITE_OK) {
        const std::string error = message ? message : "sql error";
        sqlite3_free(message);
        throw SqliteError(error);
    }
}

} // namespace search_core
