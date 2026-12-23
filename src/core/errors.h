// The exceptions that the Python implementation raised for invalid user
// input (ValueError) and missing executables (FileNotFoundError).
#pragma once

#include <stdexcept>
#include <string>

namespace search_core {

class ValueError : public std::runtime_error
{
public:
    explicit ValueError(const std::string& message)
        : std::runtime_error(message)
    {
    }
};

} // namespace search_core
