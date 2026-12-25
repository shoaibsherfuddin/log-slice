// Writes an invented service log that covers one day: make-log sorted|late|shuffled BYTES > FILE
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>

int main(int argc, char** argv) {
    if (argc != 3) return 2;
    const bool late = !std::strcmp(argv[1], "late"), shuffled = !std::strcmp(argv[1], "shuffled");
    if (!late && !shuffled && std::strcmp(argv[1], "sorted") != 0) return 2;
    const std::uint64_t bytes = std::strtoull(argv[2], nullptr, 10);
    constexpr std::uint64_t day = 86'400'000;  // Milliseconds.
    constexpr const char* levels[] = {"INFO ", "INFO ", "INFO ", "WARN ", "ERROR"};
    constexpr const char* what[] = {"request finished", "cache miss", "retrying upstream", "session refreshed"};
    std::mt19937_64 random(1);
    std::uint64_t written = 0;
    while (written < bytes) {
        std::uint64_t ms = static_cast<std::uint64_t>(static_cast<double>(written) / static_cast<double>(bytes) * day);
        const std::uint64_t r = random();
        // Late: one line in fifty was held up for as long as thirty seconds.
        if (late && r % 50 == 0) ms -= ms < 30'000 ? ms : (r >> 8) % 30'000;
        if (shuffled) ms = (r >> 8) % day;
        const auto part = [&](std::uint64_t unit, std::uint64_t limit) { return static_cast<int>(ms / unit % limit); };
        const int n = std::printf("2031-03-03T%02d:%02d:%02d.%03dZ %s worker-%02d request=%016llx %s in %d ms\n",
                                  part(3'600'000, 24), part(60'000, 60), part(1000, 60), part(1, 1000),
                                  levels[r % 5], static_cast<int>(r >> 32 & 31), static_cast<unsigned long long>(random()),
                                  what[r >> 40 & 3], static_cast<int>(r >> 48 & 1023));
        if (n < 0) return 1;
        written += static_cast<std::uint64_t>(n);
    }
}
