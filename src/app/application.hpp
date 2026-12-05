#pragma once
#include <filesystem>
#include <string>

namespace notaker {
struct Options {
    std::filesystem::path library;
    bool scratch{};
    int smoke_seconds{};
    std::string activation;
    std::string startup_message;
    bool remember_library{};
};

int run_application(const Options&);
}  // namespace notaker
