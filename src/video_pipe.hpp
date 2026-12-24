// SPDX-License-Identifier: MIT
#pragma once
#include "scene.hpp"
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <functional>
#include <exception>
#include <mutex>
#include <thread>

namespace forge {
// At most two frames (writer and producer). One owner of the stream until
// finish(). Worker failures propagate to the producer before any cache commit.
class VideoPipe {
    using Clock = std::chrono::steady_clock;
    std::mutex mu;
    std::condition_variable cv;
    bool stop = false, full = false, failed = false;
    std::vector<u8> pixels;
    std::thread worker;
    std::function<void(const std::vector<u8>&)> write;
    std::exception_ptr failure;
    double ms = 0.;
    std::uint64_t total = 0;
    int count = 0;

    void run() {
        std::unique_lock<std::mutex> lock(mu);
        for (;;) {
            cv.wait(lock, [&] { return stop || full; });
            if (!full)
                break;
            lock.unlock();
            auto t = Clock::now();
            std::exception_ptr error;
            try {
                write(pixels);
            } catch (...) {
                error = std::current_exception();
            }
            const bool ok = !error;
            ms += std::chrono::duration<double, std::milli>(Clock::now() - t).count();
            if (ok) {
                ++count;
                total += pixels.size();
            }
            lock.lock();
            full = false;
            failed = !ok;
            failure = error;
            cv.notify_all();
            if (!ok || stop)
                break;
        }
    }
    void join() {
        if (!worker.joinable())
            return;
        {
            std::lock_guard<std::mutex> lock(mu);
            stop = true;
        }
        cv.notify_all();
        worker.join();
    }

  public:
    explicit VideoPipe(size_t n)
        : VideoPipe(n, [](const std::vector<u8>& data) {
              if (std::fwrite(data.data(), 1, data.size(), stdout) != data.size() || std::fflush(stdout) != 0)
                  throw std::runtime_error("Output stream closed");
          }) {}
    VideoPipe(size_t n, std::function<void(const std::vector<u8>&)> fn) : pixels(n), write(std::move(fn)) {
        if (!write || !n)
            throw std::runtime_error("Invalid video sink");
        worker = std::thread(&VideoPipe::run, this);
    }
    ~VideoPipe() { join(); }
    void put(std::vector<u8>& frame) {
        std::unique_lock<std::mutex> lock(mu);
        cv.wait(lock, [&] { return !full || failed || stop; });
        if (failure)
            std::rethrow_exception(failure);
        if (stop || failed)
            throw std::runtime_error("Output stream closed");
        if (frame.size() != pixels.size())
            throw std::runtime_error("Video frame size changed");
        frame.swap(pixels);
        full = true;
        lock.unlock();
        cv.notify_one();
    }
    struct Stats {
        std::uint64_t bytes;
        int frames;
        double writeMs;
    };
    Stats finish() {
        join();
        if (failure)
            std::rethrow_exception(failure);
        if (failed)
            throw std::runtime_error("Output stream closed");
        return {total, count, ms};
    }
};
} // namespace forge
