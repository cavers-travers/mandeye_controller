#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

namespace mandeye
{

//! Turns one MJPEG frame from a USB (UVC) camera into a standalone JPEG file, without decoding it.
//! Keeps the bytes up to the end-of-image marker, and inserts the standard Huffman tables when the
//! camera left them out (many UVC cameras do; such a frame is not a valid .jpg for most viewers).
//! Returns an empty vector when the frame is not a complete JPEG.
std::vector<uint8_t> completeMjpegFrame(const uint8_t* data, size_t size);

} // namespace mandeye
