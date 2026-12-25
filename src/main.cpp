#include <sys/resource.h>

#include <charconv>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <optional>
#include <vector>

#include "log_slice.h"

namespace {

constexpr const char* usage =
    "usage: log-slice index FILE...  [--block BYTES]\n"
    "       log-slice query FILE...  --from TIME --to TIME  [--scan] [--stats]\n"
    "\n"
    "TIME is like 2031-03-03T09:00:00Z. Records from TIME up to, but not including, TIME are\n"
    "printed in file order. The exit code is 0 if there were any, 1 if not and 2 after an error.\n";

struct Misuse : Error {
    using Error::Error;
};

struct Options {
    std::vector<std::string> files;
    std::optional<Time> from, to;
    std::uint64_t block = default_block;
    bool scan = false, stats = false;
};

Options parse(const std::string& command, const std::vector<std::string>& args) {
    Options o;
    const bool query = command == "query";
    if (!query && command != "index") throw Misuse("unknown command: " + command);
    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string& arg = args[i];
        auto value = [&]() -> const std::string& {
            if (++i == args.size()) throw Misuse(arg + " needs a value");
            return args[i];
        };
        auto time = [&] {
            const std::string& text = value();
            const auto parsed = leading_timestamp(text);
            // Only the time itself: a space is fine between the date and the time, not after them.
            if (!parsed || text.find_first_of(" \t\r\n", 11) != std::string::npos) {
                throw Misuse(arg + " needs a time like 2031-03-03T09:00:00Z, not " + text);
            }
            return *parsed;
        };
        if (query && arg == "--from") o.from = time();
        else if (query && arg == "--to") o.to = time();
        else if (query && arg == "--scan") o.scan = true;
        else if (query && arg == "--stats") o.stats = true;
        else if (!query && arg == "--block") {
            const std::string& text = value();
            const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), o.block);
            if (error != std::errc() || end != text.data() + text.size() || o.block == 0) {
                throw Misuse("--block needs a number of bytes");
            }
        } else if (arg.starts_with("--")) throw Misuse("unknown option: " + arg);
        else o.files.push_back(arg);
    }
    if (o.files.empty()) throw Misuse("name at least one file");
    if (query && (!o.from || !o.to)) throw Misuse("query needs --from and --to");
    if (query && *o.from >= *o.to) throw Misuse("--from must be before --to");
    return o;
}

double peak_memory_mb() {
    rusage used{};
    getrusage(RUSAGE_SELF, &used);
#ifdef __APPLE__
    return static_cast<double>(used.ru_maxrss) / 1e6;
#else
    return static_cast<double>(used.ru_maxrss) * 1024 / 1e6;
#endif
}

int run_index(const Options& o) {
    for (const std::string& file : o.files) {
        const auto start = std::chrono::steady_clock::now();
        const IndexInfo info = build_index(file, o.block);
        const std::chrono::duration<double, std::milli> took = std::chrono::steady_clock::now() - start;
        std::printf("%s: %llu blocks, %llu index bytes for %llu log bytes, %.0f ms, %.1f MB peak memory\n",
                    index_path(file).c_str(), static_cast<unsigned long long>(info.blocks),
                    static_cast<unsigned long long>(info.index_bytes),
                    static_cast<unsigned long long>(info.log_bytes), took.count(), peak_memory_mb());
    }
    return 0;
}

int run_query(const Options& o) {
    std::setvbuf(stdout, nullptr, _IOFBF, 1 << 20);
    std::uint64_t records = 0;
    bool unreadable = false;
    for (const std::string& file : o.files) {
        const auto start = std::chrono::steady_clock::now();
        const Report r = query(file, {*o.from, *o.to}, o.scan ? Mode::scan : Mode::index_if_usable,
                               [](std::string_view s) { std::fwrite(s.data(), 1, s.size(), stdout); });
        const std::chrono::duration<double, std::milli> took = std::chrono::steady_clock::now() - start;
        if (std::fflush(stdout) != 0 || std::ferror(stdout)) throw Error("cannot write the output");
        records += r.records;
        if (!r.why_not.empty()) {
            std::fprintf(stderr, "%s: reading the whole file, because %s\n", file.c_str(), r.why_not.c_str());
        }
        if (r.no_times) {
            unreadable = true;
            std::fprintf(stderr, "%s: no line starts with a time like 2031-03-03T09:00:00Z\n", file.c_str());
        }
        if (r.ends_mid_line) std::fprintf(stderr, "%s: the last record may be incomplete\n", file.c_str());
        if (o.stats) {
            std::fprintf(stderr, "%s: %llu records, %s, read %llu of %llu bytes, %.1f ms, %.1f MB peak memory\n",
                         file.c_str(), static_cast<unsigned long long>(r.records),
                         r.used_index ? "index" : "full scan", static_cast<unsigned long long>(r.bytes_read),
                         static_cast<unsigned long long>(r.log_bytes), took.count(), peak_memory_mb());
        }
    }
    if (unreadable) return 2;
    return records > 0 ? 0 : 1;
}

}  // namespace

int main(int argc, char** argv) {
    try {
        if (argc < 2) throw Misuse("choose a command");
        const std::string command = argv[1];
        if (command == "--help" || command == "-h") {
            std::cout << usage;
            return 0;
        }
        const Options options = parse(command, {argv + 2, argv + argc});
        return command == "index" ? run_index(options) : run_query(options);
    } catch (const Misuse& e) {
        std::cerr << "log-slice: " << e.what() << "\n\n" << usage;
    } catch (const std::exception& e) {
        std::cerr << "log-slice: " << e.what() << "\n";
    }
    return 2;
}
