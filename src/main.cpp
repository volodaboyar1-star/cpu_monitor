#include <cstdlib>
#include <iostream>

#include "app.h"

int main(int argc, char** argv) {
    try {
        cpumon::Application app(argc, argv);
        return app.run();
    } catch (const std::exception& ex) {
        std::cerr << "Fatal error: " << ex.what() << '\n';
        return EXIT_FAILURE;
    }
}
