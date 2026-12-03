#pragma once
#include <filesystem>
#include <string>

namespace notaker {
struct Options {
    std::filesystem::path library;
    bool scratch{};
    int smoke_seconds{};
    std::string activation;
};

int run_application(const Options&);
}  // namespace notaker
