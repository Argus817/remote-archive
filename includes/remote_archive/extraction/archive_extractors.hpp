#pragma once

#include "remote_archive/extraction/extractor_registry.hpp"

namespace remote_archive::extraction {

void register_builtin_extractors(ExtractorRegistry& registry);

}
