#pragma once
#include <cstdint>
#include <optional>
#include <string_view>

// Nanoseconds since 1970 in UTC.
using Time = std::int64_t;

// Reads the RFC 3339 timestamp at the start of a line, such as 2031-03-03T09:00:00.125Z or
// 2031-03-03 09:00:00+01:00. Nothing is returned unless it is complete, valid and followed by a
// space, a tab or the end of the line. A time without a zone is not accepted.
std::optional<Time> leading_timestamp(std::string_view line);
