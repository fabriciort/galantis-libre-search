// Entry point of the search command.
#include "controller.h"

#include <exception>
#include <iostream>

int main(int argc, char** argv)
{
    try {
        return search_core::controller_main(argc, argv);
    } catch (const std::exception& error) {
        std::cerr << error.what() << "\n";
        return 1;
    }
}
