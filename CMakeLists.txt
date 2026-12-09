cmake_minimum_required(VERSION 3.20)

if(POLICY CMP0167)
    cmake_policy(SET CMP0167 NEW)
endif()

project(remote_archive
    VERSION 0.1.0
    DESCRIPTION "Remote archive extraction client and server"
    LANGUAGES CXX
)

find_package(Boost REQUIRED COMPONENTS system)
find_package(LibArchive REQUIRED)

add_library(remote_archive_catalog
    src/archive_catalog.cpp
)
target_include_directories(remote_archive_catalog PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/includes"
)
target_link_libraries(remote_archive_catalog PUBLIC LibArchive::LibArchive)

add_library(remote_archive_extraction
    src/extraction/extractor_registry.cpp
    src/extraction/archive_extractors.cpp
)
target_include_directories(remote_archive_extraction PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/includes"
)
target_link_libraries(remote_archive_extraction PUBLIC LibArchive::LibArchive)

add_library(remote_archive_server_lib
    src/server_api.cpp
)
target_compile_features(remote_archive_server_lib PUBLIC cxx_std_20)
target_include_directories(remote_archive_server_lib PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/includes"
)
target_link_libraries(remote_archive_server_lib PUBLIC
    Boost::system
    remote_archive_catalog
)

add_library(remote_archive_client_lib
    src/client_api.cpp
)
target_compile_features(remote_archive_client_lib PUBLIC cxx_std_20)
target_include_directories(remote_archive_client_lib PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/includes"
)
target_link_libraries(remote_archive_client_lib PUBLIC
    Boost::system
    remote_archive_extraction
)

add_executable(remote_archive_server
    src/server.cpp
)
target_link_libraries(remote_archive_server PRIVATE remote_archive_server_lib)

add_executable(remote_archive_client
    src/client.cpp
)
target_link_libraries(remote_archive_client PRIVATE remote_archive_client_lib)

include(CTest)

if(BUILD_TESTING)
    add_executable(extractor_registry_test
        tests/extractor_registry_test.cpp
    )
    target_link_libraries(extractor_registry_test PRIVATE remote_archive_extraction)
    add_test(NAME extractor_registry_test COMMAND extractor_registry_test)

    add_executable(archive_extractor_test
        tests/archive_extractor_test.cpp
    )
    target_link_libraries(archive_extractor_test PRIVATE
        remote_archive_extraction
        remote_archive_catalog
    )
    add_test(NAME archive_extractor_test COMMAND archive_extractor_test)

    add_executable(archive_listing_test
        tests/archive_listing_test.cpp
    )
    target_include_directories(archive_listing_test PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/includes"
    )
    target_link_libraries(archive_listing_test PRIVATE Boost::system)
    add_test(NAME archive_listing_test COMMAND archive_listing_test)

    add_executable(archive_catalog_test
        tests/archive_catalog_test.cpp
    )
    target_link_libraries(archive_catalog_test PRIVATE remote_archive_catalog)
    add_test(NAME archive_catalog_test COMMAND archive_catalog_test)

    find_package(Threads REQUIRED)
    add_executable(client_server_api_test
        tests/client_server_api_test.cpp
    )
    target_link_libraries(client_server_api_test PRIVATE
        remote_archive_client_lib
        remote_archive_server_lib
        Threads::Threads
    )
    add_test(NAME client_server_api_test COMMAND client_server_api_test)
endif()

foreach(target IN ITEMS
    remote_archive_server
    remote_archive_catalog
    remote_archive_extraction
    remote_archive_server_lib
    remote_archive_client_lib
    remote_archive_client
    extractor_registry_test
    archive_extractor_test
    archive_listing_test
    archive_catalog_test
    client_server_api_test
)
    if(NOT TARGET ${target})
        continue()
    endif()

    target_compile_features(${target} PRIVATE cxx_std_20)
    set_target_properties(${target} PROPERTIES
        CXX_EXTENSIONS OFF
    )
    target_include_directories(${target} PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/includes"
    )

    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /permissive-)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
    endif()
endforeach()