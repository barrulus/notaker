#include <csignal>
#include <cstdlib>
#include <iostream>
#include <stdexcept>

#include "application.hpp"

int main(int argc, char** argv) {
    std::signal(SIGPIPE, SIG_IGN);
    try {
        notaker::Options options;
        const char* home = std::getenv("HOME");
        options.library = std::filesystem::path(home ? home : ".") / "Documents" / "NoTaker";
        if (const char* token = std::getenv("XDG_ACTIVATION_TOKEN"))
            options.activation = token;
        for (int i = 1; i < argc; ++i) {
            std::string arg = argv[i];
            if (arg == "--help" || arg == "-h") {
                std::cout
                    << "NoTaker — local notebooks and journal\n\nUsage: notaker [--library "
                       "DIRECTORY] [--scratch]\n\n  --scratch       Open the notaker-scratch "
                       "window\n  --library PATH  Use a portable library directory\n  --version    "
                       "   Show version\n  --smoke SECONDS Exit after a GUI smoke test\n\nMain app "
                       "ID: notaker\nScratch app ID: notaker-scratch\n";
                return 0;
            }
            if (arg == "--version") {
                std::cout << "NoTaker 0.1.0\n";
                return 0;
            }
            if (arg == "--scratch")
                options.scratch = true;
            else if (arg == "--library" && i + 1 < argc)
                options.library = argv[++i];
            else if (arg == "--smoke" && i + 1 < argc)
                options.smoke_seconds = std::stoi(argv[++i]);
            else
                throw std::runtime_error("Unknown or incomplete option: " + arg);
        }
        return notaker::run_application(options);
    } catch (const std::exception& e) {
        std::cerr << "NoTaker: " << e.what() << '\n';
        return 1;
    }
}
