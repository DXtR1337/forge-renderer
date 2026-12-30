// SPDX-License-Identifier: MIT
// Many threads read pictures at the same time, each through an FFmpeg of its own. A child that inherits the
// pipe of its neighbour keeps it open, and then both wait for ever.
#include "film.hpp"
#include <atomic>
#include <chrono>
#include <iostream>
#include <thread>
using namespace forge;
namespace {
constexpr int threads = 12, rounds = 8;
std::atomic<int> done{0}, wrong{0};
// A picture with a plain header, big enough to need more than one write into the pipe.
film::Bytes picture(int side, u8 shade) {
    const std::string head = "P6\n" + std::to_string(side) + " " + std::to_string(side) + "\n255\n";
    film::Bytes out(head.begin(), head.end());
    out.resize(out.size() + size_t(side) * size_t(side) * 3, shade);
    return out;
}
void read(int number) {
    const u8 shade = u8(20 * number + 5);
    const auto file = picture(300 + number, shade);
    for (int i = 0; i < rounds; ++i) {
        try {
            const Picture p = film::decodePicture(file);
            if (p.width != 300 + number || p.height != p.width || p.rgba.front() != shade ||
                p.rgba.back() != 255)
                ++wrong;
        } catch (const std::exception& e) {
            std::cerr << e.what() << '\n';
            ++wrong;
        }
        ++done;
    }
}
} // namespace
int main() {
    try {
        (void)film::decodePicture(picture(8, 40));
    } catch (const std::exception& e) {
        std::cerr << "Skipped, no picture can be read here: " << e.what() << '\n';
        return 77;
    }
    std::vector<std::thread> all;
    for (int i = 0; i < threads; ++i)
        all.emplace_back(read, i);
    using clock = std::chrono::steady_clock;
    for (const auto start = clock::now(); done < threads * rounds;) {
        if (clock::now() - start > std::chrono::seconds(120)) {
            std::cerr << "Only " << done << " of " << threads * rounds
                      << " pictures came, the readers are stuck\n";
            std::_Exit(1);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    for (auto& t : all)
        t.join();
    std::cout << done << " pictures read by " << threads << " threads, " << wrong << " of them wrong\n";
    return wrong ? 1 : 0;
}
