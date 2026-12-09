#pragma once

#include "remote_archive/extraction/archive_extractor.hpp"

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>

namespace remote_archive::extraction {

class ExtractorRegistry {
public:
    using Factory = std::function<std::unique_ptr<ArchiveExtractor>()>;

    void register_extractor(std::string format_id, Factory factory);
    [[nodiscard]] std::unique_ptr<ArchiveExtractor> create(
        std::string_view format_id) const;

private:
    std::unordered_map<std::string, Factory> factories_;
};

}
