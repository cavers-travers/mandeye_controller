#pragma once
#include "save_laz.h"
#include <deque>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <unordered_map>

namespace mandeye
{
struct ScanChunk
{
	LidarPointsBufferPtr points;
	LidarIMUBufferPtr imu;
	std::unordered_map<uint32_t, std::string> lidars;
	std::optional<std::deque<std::string>> gnss;
	std::optional<std::deque<std::string>> gnssRaw;
	// A stop scan is one 30 s file (about 12M points with two Mid-360); keep all of it.
	bool stationary{false};
};

// Returns only after the LAZ and its accompanying files have been written and synced.
// The saved status describes this chunk before its result is published to the live panel.
LazStats saveScanData(const ScanChunk& data,
					  const std::filesystem::path& directory,
					  int chunk,
					  const std::function<std::string(const LazStats&)>& statusReport);
} // namespace mandeye
