#include "remote_archive/extraction/extractor_registry.hpp"

#include <stdexcept>
#include <utility>

namespace remote_archive::extraction {

void ExtractorRegistry::register_extractor(std::string format_id, Factory factory) {
    if (format_id.empty()) {
        throw std::invalid_argument("Extractor format ID cannot be empty");
    }
    if (!factory) {
        throw std::invalid_argument("Extractor factory cannot be empty");
    }

    const auto [iterator, inserted] =
        factories_.try_emplace(std::move(format_id), std::move(factory));
    if (!inserted) {
        throw std::invalid_argument("An extractor is already registered for format: " +
                                    iterator->first);
    }
}

std::unique_ptr<ArchiveExtractor> ExtractorRegistry::create(
    std::string_view format_id) const {
    const auto iterator = factories_.find(std::string(format_id));
    if (iterator == factories_.end()) {
        throw std::invalid_argument("No extractor is registered for format: " +
                                    std::string(format_id));
    }

    auto extractor = iterator->second();
    if (!extractor) {
        throw std::runtime_error("Extractor factory returned an empty extractor for format: " +
                                 std::string(format_id));
    }
    return extractor;
}

}
