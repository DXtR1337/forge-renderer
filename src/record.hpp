// SPDX-License-Identifier: MIT
#pragma once
#include "drawing.hpp"
#include <iosfwd>
#include <set>

namespace forge {
struct RecordOptions {
    bool drawn = false;      // for --path ink. Otherwise the poses carry light, for the traced paths
    bool lean = false;       // a stream prepares fewer frames ahead and keeps fewer paintings
    bool partial = false;    // leave out what the reader does not know, instead of stopping
    std::string track = "h"; // the wide or the upright camera of the shot
    float aspect = 16.f / 9.f;
    int height = 1080;         // of the picture, which decides how large the paintings are kept
    int start = 0, frames = 1; // the frames somebody is going to ask for
    std::function<Picture(const std::vector<u8>&)> decode; // bytes of one picture file to RGBA
    std::ostream* notes = nullptr;
    std::set<std::string>* unknown = nullptr; // collects the names nobody knows, and nothing is refused
};
// Read one shot of a recorded scene, DIR/ujecia/NAME.json, with the actors and paintings next to it. The
// format is described in docs/record.md. Every frame of the shot can be asked for by its time.
World readRecord(const std::filesystem::path& shot, const RecordOptions& options);
// Read shots, or pieces of them, one after the other from a stream, straight out of the memory of the program
// that records them. HOME holds the paintings they share. Frames count from the first one that arrives.
World readRecords(std::istream& in, const std::filesystem::path& home, const RecordOptions& options);
// What a stream asks for and Forge does not know, without drawing it: a line for every name, with the number
// of its piece in front. Neither paintings nor a graphics card are needed.
void listUnknown(std::istream& in, const std::filesystem::path& home, const RecordOptions& options,
                 std::ostream& out);
} // namespace forge
