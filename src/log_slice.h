#pragma once
#include <cstdint>
#include <functional>
#include <stdexcept>
#include <string>
#include <string_view>

#include "timestamp.h"

// A record is a line that starts with a timestamp, plus the lines after it that do not.

struct Error : std::runtime_error {
    using std::runtime_error::runtime_error;
};

struct Range {
    Time from;
    Time to;  // Not included.
};

struct IndexInfo {
    std::uint64_t log_bytes;
    std::uint64_t index_bytes;
    std::uint64_t blocks;
};

struct Report {
    std::uint64_t records = 0;
    std::uint64_t bytes_read = 0;
    std::uint64_t log_bytes = 0;
    bool used_index = false;
    std::string why_not;        // Why an existing index was not used.
    bool no_times = false;       // No line of a log that is not empty starts with a time.
    bool ends_mid_line = false;  // The log does not end with a line break.
};

enum class Mode { index_if_usable, scan };
using Sink = std::function<void(std::string_view)>;

inline constexpr std::uint64_t default_block = 64 * 1024;

std::string index_path(const std::string& log);

// Writes the index next to the log, replacing an older one in a single step.
IndexInfo build_index(const std::string& log, std::uint64_t block_bytes = default_block);

// Passes on every matching record in file order. If there is no index, or it is seen not to
// fit the log, the whole file is read. An edit in the middle followed by growth is not seen.
Report query(const std::string& log, Range range, Mode mode, const Sink& sink);
