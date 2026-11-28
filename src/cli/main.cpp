#include "nanozip/nanozip.hpp"

#include <iostream>
#include <string>

int main(int argc, char** argv) {
    if (argc > 1) {
        std::string arg = argv[1];
        if (arg == "--version" || arg == "-v") {
            std::cout << "NanoZip " << nanozip::version() << '\n';
            return 0;
        }
        if (arg == "--help" || arg == "-h") {
            std::cout << "NanoZip " << nanozip::version() << " - Small files. Zero loss.\n"
                      << "Usage: nanozip [--version] [--help]\n";
            return 0;
        }
    }

    std::cout << "NanoZip " << nanozip::version() << " (setup skeleton)\n";
    return 0;
}
