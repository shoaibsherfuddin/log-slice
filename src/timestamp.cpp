#include "timestamp.h"

#include <chrono>

namespace {

struct Reader {
    std::string_view text;
    std::size_t next = 0;

    bool take(char c) {
        if (next >= text.size() || text[next] != c) return false;
        ++next;
        return true;
    }

    // Exactly this many digits, or -1.
    int digits(int count) {
        int value = 0;
        for (; count > 0; --count, ++next) {
            if (next >= text.size() || text[next] < '0' || text[next] > '9') return -1;
            value = value * 10 + (text[next] - '0');
        }
        return value;
    }
};

bool within(int value, int low, int high) { return value >= low && value <= high; }

}  // namespace

std::optional<Time> leading_timestamp(std::string_view line) {
    Reader r{line};
    const int year = r.digits(4);
    if (!within(year, 1700, 2200) || !r.take('-')) return {};  // The range 64 bits can hold.
    const int month = r.digits(2);
    if (!within(month, 1, 12) || !r.take('-')) return {};
    const int day = r.digits(2);
    const std::chrono::year_month_day date{std::chrono::year(year),
                                           std::chrono::month(static_cast<unsigned>(month)),
                                           std::chrono::day(static_cast<unsigned>(day < 0 ? 0 : day))};
    if (!date.ok() || !(r.take('T') || r.take(' '))) return {};
    const int hour = r.digits(2);
    if (!within(hour, 0, 23) || !r.take(':')) return {};
    const int minute = r.digits(2);
    if (!within(minute, 0, 59) || !r.take(':')) return {};
    const int second = r.digits(2);
    if (!within(second, 0, 60)) return {};  // 60 is a leap second and counts as the next one.

    Time fraction = 0;
    if (r.take('.')) {
        Time unit = 1'000'000'000;
        for (int digit; (digit = r.digits(1)) >= 0;) {
            unit /= 10;
            if (unit == 0) return {};
            fraction += digit * unit;
        }
        if (unit == 1'000'000'000) return {};
    }

    int offset = 0;  // Minutes to subtract to get UTC.
    if (!r.take('Z')) {
        const int sign = r.take('+') ? 1 : r.take('-') ? -1 : 0;
        if (sign == 0) return {};
        const int hours = r.digits(2);
        if (!within(hours, 0, 23) || !r.take(':')) return {};
        const int minutes = r.digits(2);
        if (!within(minutes, 0, 59)) return {};
        offset = sign * (hours * 60 + minutes);
    }
    if (r.next < line.size()) {
        const char after = line[r.next];
        if (after != ' ' && after != '\t' && after != '\r' && after != '\n') return {};
    }

    const Time days = std::chrono::sys_days(date).time_since_epoch().count();
    const Time seconds = ((days * 24 + hour) * 60 + minute - offset) * 60 + second;
    return seconds * 1'000'000'000 + fraction;
}
