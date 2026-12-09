#include "remote_archive/extraction/extractor_registry.hpp"

#include <iostream>
#include <stdexcept>
#include <string>

namespace {

class TestExtractor final : public remote_archive::extraction::ArchiveExtractor {
public:
    remote_archive::extraction::ExtractionResult extract(
        remote_archive::extraction::ArchiveInput&,
        const std::filesystem::path&,
        std::string_view,
        std::stop_token) override {
        return {remote_archive::extraction::ExtractionStatus::completed};
    }
};

void expect_invalid_argument(auto&& operation, const std::string& message) {
    try {
        operation();
    } catch (const std::invalid_argument&) {
        return;
    }
    throw std::runtime_error(message);
}

}

int main() {
    using remote_archive::extraction::ExtractorRegistry;

    ExtractorRegistry registry;
    registry.register_extractor("test-format", [] {
        return std::make_unique<TestExtractor>();
    });

    if (!registry.create("test-format")) {
        throw std::runtime_error("Registered format did not create an extractor");
    }

    expect_invalid_argument(
        [&] { (void)registry.create("unknown-format"); },
        "Unknown formats must be rejected");
    expect_invalid_argument(
        [&] {
            registry.register_extractor(
                "", [] { return std::make_unique<TestExtractor>(); });
        },
        "Empty format IDs must be rejected");
    expect_invalid_argument(
        [&] {
            registry.register_extractor(
                "test-format", [] { return std::make_unique<TestExtractor>(); });
        },
        "Duplicate format IDs must be rejected");

    std::cout << "Extractor registry tests passed\n";
}
