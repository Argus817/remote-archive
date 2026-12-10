# Remote Archive

## Project overview

Remote Archive is a C++20 client/server application. The client browses archives stored under a server root, selects one, and extracts it locally. Archive bytes are fetched in ranges and fed directly to the extractor; the client does not save a complete archive copy.

| Area | Current implementation |
|---|---|
| Formats | ZIP, 7z, RAR, TAR, gzip, and TAR.GZ |
| Discovery | Recursive startup scan using format signatures; gzip-compressed TAR is identified through LibArchive |
| Transfer | TCP range requests; random access supports 7z |
| Extraction | LibArchive through a format-extensible extractor registry |
| Safety | Server-root path confinement; rejects archive traversal and link/special-file entries; no overwrite |
| Deferred | Resumable extraction and user-triggered cancellation |

## Architecture map

- `src/server.cpp` — command-line wrapper for the reusable server API.
- `src/server_api.cpp` — startup catalog setup, root-confined requests, and range serving.
- `includes/remote_archive/server.hpp` — server configuration and blocking server entry point.
- `src/archive_catalog.cpp` — startup signature detection, catalog creation, and extension correction.
- `includes/remote_archive/archive_catalog.hpp` — archive catalog API and record type.
- `src/client.cpp` — command-line wrapper for the reusable client API and interactive selection.
- `src/client_api.cpp` — archive listing and remote extraction operations.
- `includes/remote_archive/client.hpp` — client library function declarations.
- `includes/remote_archive/network/protocol.hpp` — versioned list/extract and range wire protocol.
- `includes/remote_archive/network/remote_archive_input.hpp` — seekable client input backed by server range requests.
- `includes/remote_archive/extraction/` — extractor interface and registry.
- `src/extraction/archive_extractors.cpp` — ZIP, 7z, RAR, TAR, gzip, and TAR.GZ handlers using LibArchive.
- `tests/` — registry, format extraction, archive listing, catalog, and client/server API integration tests.

## Dependencies and setup

Requirements: CMake 3.20+, Ninja, a C++20 compiler, Boost.System/Boost.Asio, and LibArchive.

On Arch Linux:

```bash
sudo pacman -S base-devel cmake ninja boost libarchive
```

On Debian or Ubuntu:

```bash
sudo apt install build-essential cmake ninja-build libboost-system-dev libarchive-dev
```

On Fedora:

```bash
sudo dnf install gcc-c++ cmake ninja-build boost-devel libarchive-devel
```

Configure, build, and test from the project root:

```bash
cmake --preset ninja
cmake --build --preset ninja -j
ctest --test-dir build --output-on-failure -j
```

The executables are `build/remote_archive_server` and `build/remote_archive_client`. CMake also builds the linkable `remote_archive_server_lib` and `remote_archive_client_lib` targets.

## Library API

The public headers are `remote_archive/server.hpp` and `remote_archive/client.hpp`. The client library exposes `client::list_archives()` and `client::extract_archive()`. Client connection failures throw `client::ConnectionError`, which GUI callers can catch and report separately. The server library exposes `server::run_server()`, configured with an archive root, listen address, port, and optional logging callback. `run_server()` blocks until its stop token is requested; an active client request is handled before it returns. Request errors are sent to the logging callback when provided, or propagated from `run_server()` otherwise.

These APIs perform synchronous network and extraction work. GUI applications should call them from a worker thread and marshal results or log messages back to the UI thread. A GUI target in this CMake project can link directly to the library targets; an external project can include this project with `add_subdirectory()`.

## Run

Create the server archive root, place archives in it, and start the server:

```bash
mkdir -p archives
./build/remote_archive_server ./archives 127.0.0.1 9000
```

Server arguments: `<archive-root> <listen-address> <port>`. Nested directories are scanned. Use a reachable interface address and allow the port through the firewall for another machine.

In another terminal, list archives:

```bash
./build/remote_archive_client 127.0.0.1 9000 list
```

Prompt for an archive selection and extract it:

```bash
./build/remote_archive_client 127.0.0.1 9000 select
```

Or request a known archive directly:

```bash
./build/remote_archive_client 127.0.0.1 9000 zip manuals/guide.zip
./build/remote_archive_client 127.0.0.1 9000 7z backups/full.7z
./build/remote_archive_client 127.0.0.1 9000 rar backups/old.rar
./build/remote_archive_client 127.0.0.1 9000 tar source/project.tar
./build/remote_archive_client 127.0.0.1 9000 tar.gz source/project.tar.gz
./build/remote_archive_client 127.0.0.1 9000 gzip logs/service.log.gz
```

The optional destination directory can also be supplied to `select` or a direct request. When omitted, extraction creates a directory in the current working directory named after the archive without its extension (`project` for `project.tar.gz`). Before extraction, the archive is scanned to calculate its total uncompressed size. The client then displays extracted bytes out of that total and the current entry while extraction runs. The library progress callback provides both byte counts, and `client::extract_archive()` returns the final extracted byte count. Direct client arguments: `<host> <port> <format> <archive-path> [destination-directory]`. The archive path is relative to the server root. Standalone gzip writes one file, removing `.gz` or `.gzip` from its name. TAR and TAR.GZ extract their contained entries; `.tgz` is also recognized as TAR.GZ.

## Extending formats

Implement `ArchiveExtractor` and register a factory for its format ID in `ExtractorRegistry`. The extractor reads through `ArchiveInput`, which provides bounded reads, seeking, and size queries without staging the archive locally.

## Limitations and next work

- Startup detection currently supports ZIP, 7z, RAR 4/5, USTAR, gzip, and TAR.GZ. TAR detection requires the `ustar` signature; older V7 TAR files without it are not detected. More archive formats will be added in the future.
- Detection checks signatures at byte zero except for TAR, whose signature is checked at its standard header offset. Self-extracting ZIP or RAR files with prepended executables are not recognized.
- Mismatched extensions are corrected at startup. If the corrected name already exists, the server chooses a unique name such as `_1`. If correction fails, the original filename is retained and listed with the detected type; unsupported or unreadable files are left unchanged, warned about, and omitted.
- The startup catalog is a snapshot. Files added while the server is running appear after restart. **Planned:** Update snapshot everytime list is asked by a client.
- Direct client requests still require a format ID; interactive selection uses the detected type.
- RAR reading depends on LibArchive's RAR support; encrypted or otherwise unsupported RAR variants may fail extraction.
- Directory entries are created without attempting to decompress their data. This avoids LibArchive errors on RAR entries marked as directories.
- The server handles one client connection at a time.
- Optimizations may be possible by running network, I/O operations, and decompression algorithms concurrently on the client.
- Resumable extraction and user-triggered cancellation are not implemented.
- The TCP protocol has no authentication or encryption. Bind to loopback for local testing; otherwise use only a trusted network until transport security is added.
- Server has no logging. **Planned:** Add a logger for the server which will log events at a specified logfole location.