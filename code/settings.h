#pragma once
#include <filesystem>
#include <string>
#include <vector>

namespace mandeye
{
//! Recording settings kept in MANDEYE_CONFIG.txt on the recording drive, the only place they are stored.
//! The file is plain text so anyone can change it, even on a phone.
struct Settings
{
	int fileLengthS{10}; //!< time covered by one continuous scanning LAZ file
	int stopScanS{30}; //!< duration of a stop scan
	int decimation{1}; //!< every n-th point of continuous scanning is saved; stop scans keep every point
	int cameraInstalled{0}; //!< 1: a camera should be found (warning without it); set to 1 when one is found
	int cameraIntervalMs{500}; //!< time between photos
	int lidarCount{1}; //!< lidars the scanner should find

	bool operator==(const Settings& other) const;
	bool operator!=(const Settings& other) const
	{
		return !(*this == other);
	}
};

namespace settings
{
constexpr char kFileName[] = "MANDEYE_CONFIG.txt";

//! The values the file and the menu offer, in menu order.
const std::vector<int> kFileLengthsS{1, 2, 5, 10, 20, 50};
const std::vector<int> kStopScansS{10, 20, 30, 50};
const std::vector<int> kDecimations{1, 2, 4, 6, 8, 10};
const std::vector<int> kCameraInstalled{0, 1};
const std::vector<int> kCameraIntervalsMs{200, 300, 500, 1000, 1500, 2000, 5000, 10000};
const std::vector<int> kLidarCounts{1, 2};

struct LoadResult
{
	Settings settings;
	bool created{false}; //!< the file was missing and has been written with the defaults
	std::vector<std::string> problems; //!< values that were missing or not allowed; their defaults are used
};

//! Reads the settings file; writes it with the defaults when it is missing.
//! A value that cannot be read, or is not one of the allowed ones, falls back to its default.
LoadResult load(const std::filesystem::path& file);

//! Writes the values into the file, keeping its comments and layout; lines that are missing are appended.
bool save(const std::filesystem::path& file, const Settings& settings, std::string& error);

//! 200 -> "0.2s", 1500 -> "1.5s", 10000 -> "10s"
std::string secondsText(int milliseconds);

//! One line for the panel, e.g. "10s DEC1 CAM0.5 L2", "10s DEC1 NOCAM L2" without a camera
std::string summary(const Settings& settings);

//! The value one step further in values (wrapping round), or the first one when current is not in values.
int nextValue(const std::vector<int>& values, int current);

//! The value steps positions further in values, stopping at the last one.
int stepUp(const std::vector<int>& values, int current, int steps);
} // namespace settings
} // namespace mandeye
