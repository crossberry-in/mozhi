// Example A — a C++ application that executes a Mozhi program through the
// mozhi.hpp RAII wrapper.
//
// Workflow: the Mozhi program is compiled once with the CLI, then this host
// loads the verified package and runs it. Source text (.mz) is compiled by
// `mz build`; hosts load .mzx packages only.
//
// Build (from the bindings/ directory, with the engine built):
//   g++ -std=c++17 -O2 -Wall -I include \
//      examples/cpp-app/cpp-app.cpp \
//      -L ../target/release -Wl,-rpath,<repo>/target/release \
//      -lmozhi_engine -o cpp-app
//
// Run:
//   ./cpp-app app.mzx
#include "mozhi.hpp"

#include <iostream>

int main(int argc, char **argv) {
    if (argc != 2) {
        std::cerr << "usage: " << argv[0] << " app.mzx\n";
        return 64;
    }

    std::cout << "engine ABI: " << mozhi::abi_version() << '\n';

    mozhi::Runtime runtime;
    auto result = runtime.execute_file(argv[1]);

    if (!result.ok()) {
        std::cerr << "Mozhi error: " << result.error() << '\n';
        return 1;
    }

    std::cout << "Mozhi said: " << result.output();
    return 0;
}
