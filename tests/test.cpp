// Tests without a framework: every CHECK that fails is printed, and the exit code says if any did.
#include <sys/stat.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <sstream>
#include <vector>

#include "../src/log_slice.h"

namespace fs = std::filesystem;
static int failures = 0;
#define CHECK(ok)                                                       \
    do {                                                                \
        if (!(ok)) {                                                    \
            std::cerr << __FILE__ << ":" << __LINE__ << ": " #ok "\n"; \
            ++failures;                                                 \
        }                                                               \
    } while (false)

static fs::path folder;
static std::string log_file() { return (folder / "app.log").string(); }

static void write(const std::string& text, std::ios::openmode how = std::ios::trunc) {
    std::ofstream(log_file(), std::ios::binary | how) << text;
}

static Time at(const std::string& text) {
    auto time = leading_timestamp(text);
    if (!time) throw Error("bad time in a test: " + text);
    return *time;
}

struct Answer {
    std::string text;
    Report report;
};

static Answer ask(const std::string& from, const std::string& to, Mode mode = Mode::index_if_usable) {
    Answer a;
    a.report = query(log_file(), {at(from), at(to)}, mode, [&](std::string_view s) { a.text += s; });
    return a;
}

// The reference: all times in these tests have one width, so comparing text compares times.
static std::string reference(const std::string& log, const std::string& from, const std::string& to) {
    std::string out, line;
    bool inside = false;
    std::istringstream lines(log);
    while (std::getline(lines, line)) {
        const std::size_t width = from.size();
        if (line.size() >= width && line[0] == '2' && line[width - 1] == 'Z' &&
            (line.size() == width || line[width] == ' ')) {
            const std::string time = line.substr(0, from.size());
            inside = time >= from && time < to;
        }
        if (inside) out += line + (lines.eof() ? "" : "\n");
    }
    return out;
}

static std::string second(int n) {
    char text[40];
    std::snprintf(text, sizeof text, "2031-03-03T%02d:%02d:%02dZ", n / 3600, n / 60 % 60, n % 60);
    return text;
}

static void timestamps() {
    CHECK(at("1970-01-01T00:00:00Z") == 0);
    CHECK(at("1970-01-01T00:00:01.5Z x") == 1'500'000'000);
    CHECK(at("1970-01-01 00:00:00.000000001Z\tx") == 1);
    CHECK(at("1969-12-31T23:59:59Z") == -1'000'000'000);
    CHECK(at("2031-03-03T10:00:00+01:00") == at("2031-03-03T09:00:00Z"));
    CHECK(at("2031-03-03T03:30:00-05:30") == at("2031-03-03T09:00:00Z"));
    CHECK(at("2028-03-01T00:00:00Z") - at("2028-02-29T00:00:00Z") == 86'400'000'000'000);
    CHECK(at("2000-02-29T00:00:00Z") == 951'782'400'000'000'000);
    for (const char* bad :
         {"", "2031", "2031-03-03", "2031-03-03T09:00:00", "2031-03-03T09:00:00.Z", "2031-13-01T00:00:00Z",
          "2031-02-29T00:00:00Z", "2100-02-29T00:00:00Z", "2031-03-00T00:00:00Z", "2031-03-03T24:00:00Z",
          "2031-03-03T09:60:00Z", "2031-03-03T09:00:00Zx", "2031-03-03T09:00:00.1234567890Z",
          "2031-03-03T09:00:00+1:00", "2031-03-03T09:00:00+25:00", "9999-01-01T00:00:00Z",
          " 2031-03-03T09:00:00Z", "2031-03-03t09:00:00Z", "2031-03-03T09:00:0/Z"}) {
        CHECK(!leading_timestamp(bad));
    }
}

static void duplicates_across_a_block_border() {
    std::string log;
    for (int i = 0; i < 300; ++i) log += second(i / 100) + " record " + std::to_string(i) + "\n";
    write(log);
    CHECK(build_index(log_file(), 64).blocks > 50);
    const Answer a = ask(second(1), second(2));
    CHECK(a.report.used_index && a.report.records == 100);
    CHECK(a.text == reference(log, second(1), second(2)));
    CHECK(a.report.bytes_read < log.size());
    CHECK(ask(second(1), second(1)).text.empty());
}

static void a_late_record_is_not_missed() {
    // An index of first timestamps would skip the block that hides 09:00:05 after 09:01.
    std::string log;
    for (int i = 0; i < 200; ++i) log += second(60 + i) + " on time\n";
    log.insert(log.find('\n', 1000) + 1, second(5) + " late\n");
    write(log);
    build_index(log_file(), 256);
    const Answer a = ask(second(0), second(10));
    CHECK(a.report.used_index && a.text == second(5) + " late\n");
    CHECK(a.report.bytes_read < log.size() / 2);
}

static void lines_without_a_time_belong_to_the_record_before() {
    const std::string log = "no record yet\n" + second(1) + " error\n  at main\n\n" + second(2) + " ok\n";
    write(log);
    build_index(log_file(), 1);
    CHECK(ask(second(1), second(2)).text == second(1) + " error\n  at main\n\n");
    CHECK(ask(second(0), second(9)).report.records == 2);
}

static void a_cut_off_record_is_returned_as_it_is_and_completed_later() {
    std::string log = second(1) + " one\n" + second(2) + " tw";
    write(log);
    build_index(log_file(), 1);
    Answer a = ask(second(2), second(3));
    CHECK(a.text == second(2) + " tw" && a.report.ends_mid_line);
    write("o\n  detail\n" + second(3) + " three\n", std::ios::app);
    a = ask(second(2), second(3));
    CHECK(a.report.used_index && !a.report.ends_mid_line);
    CHECK(a.text == second(2) + " two\n  detail\n");
    // Cut inside the timestamp itself, which is then completed.
    write(second(1) + " one\n2031-03-03T00:0");
    build_index(log_file(), 1);
    write("0:05Z five\n", std::ios::app);
    CHECK(ask(second(5), second(6)).text == second(5) + " five\n");
}

static std::string numbered(int from, int to, const std::string& name) {
    std::string log;
    for (int i = from; i < to; ++i) log += second(i) + " " + name + "\n";
    return log;
}

static void check_falls_back(const std::string& log, const char* reason) {
    const Answer a = ask(second(100), second(900));
    CHECK(!a.report.used_index);
    CHECK(a.report.why_not.find(reason) != std::string::npos);
    CHECK(a.text == reference(log, second(100), second(900)));
}

static void stale_indexes_are_noticed() {
    const std::string first = numbered(0, 1000, "first");
    const std::string index = index_path(log_file());

    // Rotation: the log is renamed and a new one starts, but the index keeps its name.
    write(first);
    build_index(log_file(), 512);
    fs::rename(log_file(), folder / "app.log.1");
    std::string next = numbered(0, 10, "next");
    write(next);
    check_falls_back(next, "shorter");
    next = numbered(0, 3000, "next");  // The new log has outgrown the old one.
    write(next);
    check_falls_back(next, "different content");

    // Copy and truncate: the same file and inode, with new content.
    write(first);
    build_index(log_file(), 512);
    CHECK(truncate(log_file().c_str(), 0) == 0);
    next = numbered(0, 3000, "again");
    write(next, std::ios::app);
    check_falls_back(next, "different content");

    // An edit in the middle that keeps the size.
    write(first);
    build_index(log_file(), 512);
    std::string edited = first;
    edited.replace(edited.find(second(500)), second(500).size(), second(100));
    write(edited);
    fs::last_write_time(log_file(), fs::last_write_time(log_file()) + std::chrono::seconds(2));
    check_falls_back(edited, "modified");

    write(first);
    fs::remove(index);
    CHECK(ask(second(1), second(2)).report.why_not.empty());  // No index is not a problem to report.
}

static void a_damaged_index_is_never_trusted() {
    const std::string log = numbered(0, 200, "x");
    write(log);
    build_index(log_file(), 512);
    std::stringstream whole;
    whole << std::ifstream(index_path(log_file()), std::ios::binary).rdbuf();
    const std::string good = whole.str();
    auto put = [&](const std::string& bytes) {
        std::ofstream(index_path(log_file()), std::ios::binary) << bytes;
    };
    for (std::size_t i = 0; i < good.size(); ++i) {
        std::string bad = good;
        bad[i] = static_cast<char>(bad[i] ^ 0x10);
        put(bad);
        const Answer a = ask(second(50), second(60));
        CHECK(!a.report.used_index && !a.report.why_not.empty() && a.report.records == 10);
    }
    for (std::size_t size : {std::size_t{0}, std::size_t{3}, good.size() / 2, good.size() - 1}) {
        put(good.substr(0, size));
        CHECK(!ask(second(50), second(60)).report.used_index);
    }
    put(good);
    CHECK(ask(second(50), second(60)).report.used_index);
}

// The checksum of an index, so that a test can write one that only its content gives away.
static std::uint64_t fnv(const std::string& bytes) {
    std::uint64_t h = 14695981039346656037U;
    for (const char c : bytes) h = (h ^ static_cast<unsigned char>(c)) * 1099511628211U;
    return h;
}

static void an_index_with_bytes_to_spare_is_refused() {
    write(numbered(0, 200, "x"));
    CHECK(build_index(log_file(), 512).blocks > 0);
    std::stringstream whole;
    whole << std::ifstream(index_path(log_file()), std::ios::binary).rdbuf();
    std::string bytes = whole.str();
    bytes.resize(bytes.size() - sizeof(std::uint64_t));
    bytes += std::string(23, 'x');  // One byte less than another block.
    const std::uint64_t checksum = fnv(bytes);
    bytes.append(reinterpret_cast<const char*>(&checksum), sizeof checksum);
    std::ofstream(index_path(log_file()), std::ios::binary) << bytes;
    const Answer a = ask(second(50), second(60));
    CHECK(!a.report.used_index && a.report.records == 10);
}

static void an_index_that_cannot_be_read_does_not_stop_the_query() {
    write(numbered(0, 200, "x"));
    fs::remove(index_path(log_file()));
    fs::create_directory(index_path(log_file()));  // Also unreadable for root, unlike a file.
    const Answer a = ask(second(50), second(60));
    CHECK(!a.report.used_index && !a.report.why_not.empty() && a.report.records == 10);
    fs::remove(index_path(log_file()));
}

static void a_byte_order_mark_does_not_hide_the_first_record() {
    const std::string log = "\xEF\xBB\xBF" + second(1) + " one\n" + second(2) + " two\n";
    write(log);
    for (const std::uint64_t block : {std::uint64_t{1}, default_block}) {
        build_index(log_file(), block);
        const Answer a = ask(second(1), second(2));
        CHECK(a.report.used_index && a.text == log.substr(0, log.find('\n') + 1));
        CHECK(ask(second(1), second(3), Mode::scan).report.records == 2);
    }
}

static void a_log_without_any_time_is_told_apart_from_no_match() {
    write("2031-03-03T09:00:00 ERROR no zone\n2031-03-03T09:00:01+0000 ERROR no colon\n");
    CHECK(ask(second(0), second(9)).report.no_times);
    build_index(log_file(), 1);
    CHECK(ask(second(0), second(9)).report.no_times);
    write(numbered(0, 200, "x"));
    CHECK(!ask(second(900), second(901)).report.no_times);
    build_index(log_file(), 1);
    CHECK(!ask(second(900), second(901)).report.no_times);
    write("");
    CHECK(!ask(second(0), second(9)).report.no_times);
}

static void unusual_files() {
    for (const std::string& log : {std::string(), std::string("no times\nat all\n"), std::string("\n\n\n")}) {
        write(log);
        CHECK(build_index(log_file()).blocks == 0);
        CHECK(ask(second(0), second(9)).text.empty());
    }
    // A line longer than any buffer, with bytes that are not text.
    const std::string log = second(1) + " " + std::string(5'000'000, '\0') + "\n" + second(2) + " end\n";
    write(log);
    build_index(log_file());
    CHECK(ask(second(1), second(2)).text.size() == log.size() - second(2).size() - 5);
    CHECK(ask(second(2), second(3)).text == second(2) + " end\n");
    bool refused = false;
    try {
        query((folder / "missing.log").string(), {0, 1}, Mode::scan, [](std::string_view) {});
    } catch (const Error&) {
        refused = true;
    }
    CHECK(refused);
}

static void random_logs_match_the_reference() {
    std::mt19937 random(7);
    auto below = [&](int n) { return static_cast<int>(random() % static_cast<unsigned>(n)); };
    int used = 0;
    for (int round = 0; round < 3000; ++round) {
        std::string log;
        int now = 100;
        const int disorder = below(3) * below(60);
        auto grow = [&] {
            std::string more;
            for (int n = below(60); n > 0; --n) {
                now += below(3);
                more += below(8) ? second(now + (disorder ? below(disorder) : 0)) + " r" : "  more";
                more += std::string(static_cast<std::size_t>(below(30)), 'x') + "\n";
            }
            return below(4) ? more : more.substr(0, more.size() - std::min<std::size_t>(more.size(), 7));
        };
        log = grow();
        write(log);
        build_index(log_file(), static_cast<std::uint64_t>(1 + below(400)));
        if (below(2)) {
            const std::string more = grow();
            log += more;
            write(more, std::ios::app);
        }
        const int from = below(300), to = from + below(100);
        const std::string expected = reference(log, second(from), second(to));
        const Answer a = ask(second(from), second(to));
        used += a.report.used_index;
        CHECK(a.text == expected);
        CHECK(ask(second(from), second(to), Mode::scan).text == expected);
        if (failures > 5) return;
    }
    CHECK(used == 3000);
}

int main() {
    folder = fs::temp_directory_path() / ("log-slice-test-" + std::to_string(getpid()));
    fs::create_directory(folder);
    timestamps();
    duplicates_across_a_block_border();
    a_late_record_is_not_missed();
    lines_without_a_time_belong_to_the_record_before();
    a_cut_off_record_is_returned_as_it_is_and_completed_later();
    stale_indexes_are_noticed();
    a_damaged_index_is_never_trusted();
    an_index_with_bytes_to_spare_is_refused();
    an_index_that_cannot_be_read_does_not_stop_the_query();
    a_byte_order_mark_does_not_hide_the_first_record();
    a_log_without_any_time_is_told_apart_from_no_match();
    unusual_files();
    random_logs_match_the_reference();
    fs::remove_all(folder);
    std::cout << (failures ? "FAILED\n" : "all tests passed\n");
    return failures ? 1 : 0;
}
