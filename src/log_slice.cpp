#include "log_slice.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <bit>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <optional>
#include <vector>

static_assert(std::endian::native == std::endian::little, "the index is written as it is in memory");

namespace {

using u64 = std::uint64_t;

class File {
public:
    File(const std::string& path, int flags, mode_t mode = 0) : fd_(open(path.c_str(), flags, mode)) {
        if (fd_ < 0) throw Error("cannot open " + path + ": " + std::strerror(errno));
    }
    ~File() { close(fd_); }
    File(const File&) = delete;
    File& operator=(const File&) = delete;

    struct stat status() const {
        struct stat s {};
        if (fstat(fd_, &s) != 0) throw Error(std::string("cannot inspect the file: ") + std::strerror(errno));
        return s;
    }

    // Fills the whole buffer or fails. A log that shrinks while it is read is an error.
    void read(char* into, std::size_t size, u64 offset) const {
        while (size > 0) {
            const ssize_t n = pread(fd_, into, size, static_cast<off_t>(offset));
            if (n < 0 && errno == EINTR) continue;
            if (n < 0) throw Error(std::string("cannot read: ") + std::strerror(errno));
            if (n == 0) throw Error("the file became shorter while it was read");
            into += n;
            size -= static_cast<std::size_t>(n);
            offset += static_cast<u64>(n);
        }
    }

    void write(std::string_view bytes) const {
        while (!bytes.empty()) {
            const ssize_t n = ::write(fd_, bytes.data(), bytes.size());
            if (n < 0 && errno == EINTR) continue;
            if (n < 0) throw Error(std::string("cannot write: ") + std::strerror(errno));
            bytes.remove_prefix(static_cast<std::size_t>(n));
        }
    }

private:
    int fd_;
};

std::int64_t modified(const struct stat& s) {
#ifdef __APPLE__
    const timespec t = s.st_mtimespec;
#else
    const timespec t = s.st_mtim;
#endif
    return static_cast<std::int64_t>(t.tv_sec) * 1'000'000'000 + t.tv_nsec;
}

// Calls line(offset, text) for every line between two offsets. The text includes the line break.
template <class Line>
void each_line(const File& file, u64 begin, u64 end, Line line) {
    std::vector<char> buffer(static_cast<std::size_t>(std::min<u64>(end - begin, 1 << 20)));
    u64 base = begin;           // Where in the file the buffer starts.
    std::size_t filled = 0;
    std::size_t searched = 0;  // No line break before this point.
    while (base + filled < end) {
        if (filled == buffer.size()) buffer.resize(buffer.size() * 2);  // One very long line.
        const auto wanted = static_cast<std::size_t>(std::min<u64>(buffer.size() - filled, end - base - filled));
        file.read(buffer.data() + filled, wanted, base + filled);
        filled += wanted;
        std::size_t start = 0;
        while (const void* found = std::memchr(buffer.data() + searched, '\n', filled - searched)) {
            const auto after = static_cast<std::size_t>(static_cast<const char*>(found) - buffer.data()) + 1;
            line(base + start, std::string_view(buffer.data() + start, after - start));
            start = searched = after;
        }
        std::memmove(buffer.data(), buffer.data() + start, filled - start);
        filled -= start;
        base += start;
        searched = filled;
    }
    if (filled > 0) line(base, std::string_view(buffer.data(), filled));
}

// The time that a line of the log starts with. Some programs put a byte order mark before the first.
std::optional<Time> time_of(u64 offset, std::string_view line) {
    constexpr std::string_view mark = "\xEF\xBB\xBF";
    if (offset == 0 && line.starts_with(mark)) line.remove_prefix(mark.size());
    return leading_timestamp(line);
}

// FNV-1a. It finds accidents, not attackers.
u64 hash(std::string_view bytes) {
    u64 h = 14695981039346656037U;
    for (const char c : bytes) h = (h ^ static_cast<unsigned char>(c)) * 1099511628211U;
    return h;
}

struct Block {
    u64 offset;
    Time earliest;
    Time latest;
};

struct Header {
    char magic[8];
    u64 log_size;            // When the index was built.
    std::int64_t log_modified;
    u64 first_hash;          // Of the first and last few KB at that time.
    u64 last_hash;
    u64 covered;             // The blocks end here. The rest is read directly.
    u64 blocks;
};
static_assert(sizeof(Block) == 24 && sizeof(Header) == 56);
constexpr char magic[8] = {'L', 'O', 'G', 'S', 'L', 'I', 'C', '1'};

u64 hash_of(const File& log, u64 begin, u64 end) {
    std::string bytes(static_cast<std::size_t>(end - begin), '\0');
    log.read(bytes.data(), bytes.size(), begin);
    return hash(bytes);
}

constexpr u64 sample = 4096;
u64 first_hash(const File& log, u64 size) { return hash_of(log, 0, std::min(size, sample)); }
u64 last_hash(const File& log, u64 size) { return hash_of(log, size - std::min(size, sample), size); }

template <class T>
std::string_view bytes_of(const T* data, std::size_t count) {
    return {reinterpret_cast<const char*>(data), count * sizeof(T)};
}

struct Index {
    Header header;
    std::vector<Block> blocks;
};

// Reads the index, or explains why it cannot be used for this log. Both are empty if there is none.
std::optional<Index> usable_index(const std::string& path, const File& log, std::string& why_not) {
    if (access(path.c_str(), F_OK) != 0) return {};
    std::string bytes;
    try {
        const File file(path, O_RDONLY);
        bytes.resize(static_cast<std::size_t>(file.status().st_size));
        file.read(bytes.data(), bytes.size(), 0);
    } catch (const Error&) {
        why_not = "the index cannot be read";
        return {};
    }

    Index index{};
    u64 checksum = 0;
    why_not = "the index is damaged";
    if (bytes.size() < sizeof(Header) + sizeof checksum) return {};
    const std::size_t body = bytes.size() - sizeof checksum;
    std::memcpy(&checksum, bytes.data() + body, sizeof checksum);
    if (checksum != hash(std::string_view(bytes).substr(0, body))) return {};
    Header& h = index.header;
    std::memcpy(&h, bytes.data(), sizeof h);
    if (std::memcmp(h.magic, magic, sizeof magic) != 0) return {};
    const std::size_t rest = body - sizeof h;
    if (rest % sizeof(Block) != 0 || h.blocks != rest / sizeof(Block)) return {};

    const struct stat now = log.status();
    const u64 size = static_cast<u64>(now.st_size);
    why_not = "the log is shorter than when it was indexed";
    if (size < h.log_size) return {};
    why_not = "the log was modified after it was indexed";
    if (size == h.log_size && modified(now) != h.log_modified) return {};
    why_not = "the log has different content than when it was indexed";
    if (first_hash(log, h.log_size) != h.first_hash || last_hash(log, h.log_size) != h.last_hash) return {};

    why_not.clear();
    index.blocks.resize(static_cast<std::size_t>(h.blocks));
    if (h.blocks > 0) std::memcpy(index.blocks.data(), bytes.data() + sizeof h, rest);
    return index;
}

}  // namespace

std::string index_path(const std::string& log) { return log + ".lsx"; }

IndexInfo build_index(const std::string& path, u64 block_bytes) {
    const File log(path, O_RDONLY);
    const struct stat before = log.status();
    if (!S_ISREG(before.st_mode)) throw Error(path + " is not a regular file");
    const u64 size = static_cast<u64>(before.st_size);

    std::vector<Block> blocks;
    std::optional<Block> open;
    each_line(log, 0, size, [&](u64 offset, std::string_view line) {
        const auto time = time_of(offset, line);
        if (!time) return;
        // A block only ends where a record begins, so no record is ever split.
        if (open && offset - open->offset >= block_bytes) {
            blocks.push_back(*open);
            open.reset();
        }
        if (!open) open = Block{offset, *time, *time};
        open->earliest = std::min(open->earliest, *time);
        open->latest = std::max(open->latest, *time);
    });

    // The last block stays out: its last record may still be growing.
    Header header{};
    std::memcpy(header.magic, magic, sizeof magic);
    header.log_size = size;
    header.log_modified = modified(before);
    header.first_hash = first_hash(log, size);
    header.last_hash = last_hash(log, size);
    header.covered = open ? open->offset : 0;
    header.blocks = blocks.size();
    std::string bytes(bytes_of(&header, 1));
    bytes += bytes_of(blocks.data(), blocks.size());
    const u64 checksum = hash(bytes);
    bytes += bytes_of(&checksum, 1);

    const std::string target = index_path(path), unfinished = target + "." + std::to_string(getpid());
    try {
        File(unfinished, O_WRONLY | O_CREAT | O_EXCL, before.st_mode & 0777).write(bytes);
        if (std::rename(unfinished.c_str(), target.c_str()) != 0) {
            throw Error("cannot replace " + target + ": " + std::strerror(errno));
        }
    } catch (const Error&) {
        unlink(unfinished.c_str());
        throw;
    }
    return {size, bytes.size(), blocks.size()};
}

Report query(const std::string& path, Range range, Mode mode, const Sink& sink) {
    const File log(path, O_RDONLY);
    const struct stat status = log.status();
    if (!S_ISREG(status.st_mode)) throw Error(path + " is not a regular file");
    Report report;
    report.log_bytes = static_cast<u64>(status.st_size);

    bool any_time = false;
    auto read_part = [&](u64 begin, u64 end) {
        bool inside = false;
        each_line(log, begin, end, [&](u64 offset, std::string_view line) {
            if (const auto time = time_of(offset, line)) {
                any_time = true;
                inside = *time >= range.from && *time < range.to;
                report.records += inside;
            }
            if (inside) sink(line);
        });
        report.bytes_read += end - begin;
    };

    u64 rest = 0;
    if (mode == Mode::index_if_usable) {
        if (const auto index = usable_index(index_path(path), log, report.why_not)) {
            report.used_index = true;
            rest = index->header.covered;
            const auto& blocks = index->blocks;
            any_time = !blocks.empty();
            auto wanted = [&](const Block& b) { return b.latest >= range.from && b.earliest < range.to; };
            for (std::size_t i = 0; i < blocks.size();) {
                std::size_t next = i + 1;
                if (wanted(blocks[i])) {
                    while (next < blocks.size() && wanted(blocks[next])) ++next;  // Neighbours in one go.
                    if (next == blocks.size()) {  // These run on into the part without an index.
                        rest = blocks[i].offset;
                        break;
                    }
                    read_part(blocks[i].offset, blocks[next].offset);
                }
                i = next;
            }
        }
    }
    read_part(rest, report.log_bytes);
    report.no_times = report.log_bytes > 0 && !any_time;

    if (report.log_bytes > 0) {
        char last = 0;
        log.read(&last, 1, report.log_bytes - 1);
        report.ends_mid_line = last != '\n';
    }
    return report;
}
