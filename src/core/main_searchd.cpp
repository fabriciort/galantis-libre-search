// Entry point of the indexing daemon.
#include "daemon.h"

#include <exception>
#include <iostream>

int main(int argc, char** argv)
{
    try {
        return search_core::daemon_main(argc, argv);
    } catch (const std::exception& error) {
        std::cerr << error.what() << "\n";
        return 1;
    }
}
