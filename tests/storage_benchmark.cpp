#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <notaker/library.hpp>
#include <stdexcept>
#include <unistd.h>

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

int main(int argc, char** argv) {
    const auto root =
        fs::temp_directory_path() / ("notaker-storage-benchmark-" + std::to_string(::getpid()));
    try {
        const auto count = argc > 1 ? std::stoul(argv[1]) : 10000UL;
        fs::create_directories(root / "Notebooks" / "Benchmark");
        // Fixture construction is deliberately outside scan timings. These are imported
        // ordinary files, so the first scan measures durable identity adoption separately.
        for (std::size_t i = 0; i < count; ++i) {
            std::ofstream out(root / "Notebooks" / "Benchmark" /
                              ("note-" + std::to_string(i) + ".md"));
            out << "# Benchmark note " << i << "\n\nSome searchable text and `code`.\n";
            if (!out)
                throw std::runtime_error("Could not create benchmark fixture");
        }
        auto scan = [&](notaker::Library& library, const char* phase) {
            const auto begin = Clock::now();
            const auto notes = library.list_notes();
            const auto elapsed = std::chrono::duration<double>(Clock::now() - begin).count();
            if (notes.size() != count)
                throw std::runtime_error("Benchmark lost notes");
            std::cout << phase << ": " << notes.size() << " notes, " << elapsed << " seconds\n";
        };
        {
            notaker::Library library(root);
            scan(library, "first scan with durable sidecar adoption");
            std::vector<std::pair<fs::path, fs::file_time_type>> metadata;
            for (const auto& entry : fs::directory_iterator(root / ".notaker" / "metadata"))
                metadata.emplace_back(entry.path(), entry.last_write_time());
            scan(library, "warm read-only scan");
            for (const auto& [path, modified] : metadata)
                if (fs::last_write_time(path) != modified)
                    throw std::runtime_error("Read-only scan rewrote metadata");
        }
        {
            notaker::Library library(root);
            scan(library, "reopened read-only scan");
        }
        fs::remove_all(root);
    } catch (const std::exception& error) {
        std::cerr << error.what() << " (fixture retained at " << root << ")\n";
        return 1;
    }
}
