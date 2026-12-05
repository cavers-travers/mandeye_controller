#include <U8g2lib.h>

// Set I2C bus and address
#define I2C_BUS 1
#define I2C_ADDRESS 0x3c * 2
// Check https://github.com/olikraus/u8g2/wiki/u8g2setupcpp for all supported devices
static U8G2_SSD1306_128X64_NONAME_F_HW_I2C u8g2(U8G2_R0, /* reset=*/
												U8X8_PIN_NONE);

#include "../utils/ExtrasUtils.h"
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <iomanip>
#include <map>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

namespace state
{
std::mutex stateMutex;
std::string modeName;
uint64_t timestamp{0};
std::string continuousScanTarget;
std::string stopScanTarget;
int decimationStep{0}; // 0 until the controller has saved a LAZ
uint64_t pointsCount{0};
} // namespace state

struct FileGroupStats
{
	std::string label;
	int count = 0;
	double megabytes = 0.0;
};

struct ScanStats
{
	FileGroupStats lidar; // .laz in root
	FileGroupStats imu; // .csv in root
	std::vector<FileGroupStats> cameras; // one per CAMERA* dir
	std::vector<FileGroupStats> leptons; // one per LEPTON* dir
};

static void accumulateDir(const fs::path& dir, FileGroupStats& g)
{
	std::error_code ec;
	for(fs::recursive_directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
	{
		if(it->is_regular_file(ec))
		{
			g.count++;
			g.megabytes += static_cast<double>(it->file_size(ec)) / (1024.0 * 1024.0);
		}
	}
}

// The drive can disappear while it is scanned, so every filesystem call here reports errors instead of throwing.
static ScanStats scanDirectory(const std::string& path)
{
	ScanStats stats;
	std::error_code ec;
	if(path.empty() || !fs::is_directory(path, ec))
		return stats;

	for(fs::directory_iterator it(path, ec), end; !ec && it != end; it.increment(ec))
	{
		const auto& entry = *it;
		if(entry.is_regular_file(ec))
		{
			const auto ext = entry.path().extension().string();
			const auto size_mb = static_cast<double>(entry.file_size(ec)) / (1024.0 * 1024.0);
			if(ext == ".laz")
			{
				stats.lidar.count++;
				stats.lidar.megabytes += size_mb;
			}
			else if(ext == ".csv")
			{
				stats.imu.count++;
				stats.imu.megabytes += size_mb;
			}
		}
		else if(entry.is_directory(ec))
		{
			const auto dirname = entry.path().filename().string();
			if(dirname.rfind("CAMERA", 0) == 0)
			{
				FileGroupStats g;
				g.label = "CAM" + dirname.substr(6, 2); // CAMERA_1 -> CAM_1
				accumulateDir(entry.path(), g);
				stats.cameras.push_back(std::move(g));
			}
			else if(dirname.rfind("LEPTON", 0) == 0)
			{
				FileGroupStats g;
				g.label = "LEP" + dirname.substr(6, 2);
				accumulateDir(entry.path(), g);
				stats.leptons.push_back(std::move(g));
			}
		}
	}

	auto byLabel = [](const FileGroupStats& a, const FileGroupStats& b) { return a.label < b.label; };
	std::sort(stats.cameras.begin(), stats.cameras.end(), byLabel);
	std::sort(stats.leptons.begin(), stats.leptons.end(), byLabel);
	return stats;
}

// The panel fits 21 characters per line; the controller's state names are up to 29.
static std::string shortMode(const std::string& mode)
{
	static const std::map<std::string, std::string> names = {
		{"", "NO CONTROLLER"},
		{"WAIT_FOR_RESOURCES", "STARTING"},
		{"IDLE", "IDLE"},
		{"STARTING_SCAN", "REC START"},
		{"SCANNING", "RECORDING"},
		{"STOPPING", "REC SAVING"},
		{"STOPPING_STAGE_1", "REC STOPPING"},
		{"STOPPING_STAGE_2", "REC STOPPING"},
		{"STOPPED", "STOPPED"},
		{"STARTING_STOP_SCAN", "STOPSCAN HOLD"},
		{"STOP_SCAN_IN_INITIAL_PROGRESS", "STOPSCAN HOLD"},
		{"STOP_SCAN_IN_PROGRESS", "STOPSCAN"},
		{"STOPING_STOP_SCAN", "STOPSCAN SAVING"},
		{"LIDAR_ERROR", "LIDAR ERROR"},
		{"USB_IO_ERROR", "USB ERROR"},
	};
	const auto it = names.find(mode);
	return it != names.end() ? it->second : mode.substr(0, 15);
}

static bool isTimedMode(const std::string& mode)
{
	return mode == "SCANNING" || mode == "STOP_SCAN_IN_PROGRESS";
}

void clientThread()
{
	namespace keys = mandeye::extras::keys;
	mandeye::extras::startZeroMQListener([](const nlohmann::json& j) {
		std::lock_guard<std::mutex> lck(state::stateMutex);
		if(j.contains(keys::TIME))
			state::timestamp = j[keys::TIME].get<uint64_t>();
		if(j.contains(keys::MODE))
			state::modeName = j[keys::MODE].get<std::string>();
		if(j.contains(keys::CONTINUOUS_SCAN_DIRECTORY))
			state::continuousScanTarget = j[keys::CONTINUOUS_SCAN_DIRECTORY].get<std::string>();
		if(j.contains(keys::STOP_SCAN_DIRECTORY))
			state::stopScanTarget = j[keys::STOP_SCAN_DIRECTORY].get<std::string>();
		if(j.contains(keys::DECIMATION))
			state::decimationStep = j[keys::DECIMATION].get<int>();
		if(j.contains(keys::POINTS))
			state::pointsCount = j[keys::POINTS].get<uint64_t>();
	});
}

int main(void)
{
	std::thread zmqThread(clientThread);
	// GPIO chip doesn't matter for hardware I2C
	u8g2.initI2cHw(I2C_BUS);
	u8g2.setI2CAddress(I2C_ADDRESS);
	u8g2.begin();
	u8g2.setFont(u8g2_font_6x10_tr);

	// Five lines of the 6x10 font fit on 64 pixels.
	constexpr int LINE_H = 12;
	constexpr int Y0 = 10;

	std::string timedMode;
	auto timedSince = std::chrono::steady_clock::now();

	for(;;)
	{
		std::string mode, continuousPath, stopScanPath;
		uint64_t timestamp;
		int decimation;
		uint64_t points;
		{
			std::lock_guard<std::mutex> lck(state::stateMutex);
			mode = state::modeName;
			continuousPath = state::continuousScanTarget;
			stopScanPath = state::stopScanTarget;
			timestamp = state::timestamp;
			decimation = state::decimationStep;
			points = state::pointsCount;
		}

		// Recording time is measured here, from the moment the panel sees the recording start.
		const auto now = std::chrono::steady_clock::now();
		if(mode != timedMode)
		{
			timedMode = mode;
			timedSince = now;
		}

		const ScanStats stats = scanDirectory(continuousPath);
		const ScanStats stopScans = scanDirectory(stopScanPath);

		std::ostringstream l1, l2, l3, l4, l5;
		// Line 1: state, and the elapsed time while recording or stop scanning
		l1 << shortMode(mode);
		if(isTimedMode(mode))
		{
			const auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(now - timedSince).count();
			l1 << ' ' << std::setfill('0') << std::setw(2) << elapsed / 60 << ':' << std::setw(2) << elapsed % 60;
		}
		// Line 2: files of this session's continuous scan, and saved stop scans
		l2 << "LAZ:" << stats.lidar.count << " CSV:" << stats.imu.count << " SS:" << stopScans.lidar.count;
		// Line 3: decimation step and point count of the last saved LAZ (1 = every point kept)
		if(decimation > 0)
			l3 << "DEC:" << decimation << " PTS:" << std::fixed << std::setprecision(2) << points / 1e6 << 'M';
		else
			l3 << "DEC:- PTS:-";
		// Line 4: lidar time; without PPS/PTP sync Livox counts seconds since its own power-on
		const uint64_t lidarSeconds = timestamp / 1000000000ULL;
		l4 << "T:" << lidarSeconds << (lidarSeconds > 0 && lidarSeconds < 1000000000ULL ? " NO SYNC" : "");
		// Line 5: cameras and thermal cameras: file count/size in MB
		for(const auto* group : {&stats.cameras, &stats.leptons})
			for(const auto& g : *group)
				l5 << g.label << ':' << g.count << '/' << std::fixed << std::setprecision(0) << g.megabytes << "M ";
		const std::string lines[] = {l1.str(), l2.str(), l3.str(), l4.str(), l5.str()};

		u8g2.clearBuffer();
		int y = Y0;
		for(const auto& line : lines)
		{
			u8g2.drawStr(1, y, line.substr(0, 21).c_str());
			y += LINE_H;
		}
		u8g2.sendBuffer();

		// Once a second is enough for a person; scanning the drive faster competes with the lidar writes.
		std::this_thread::sleep_for(std::chrono::seconds(1));
	}
	u8g2.doneI2c();
	u8g2.doneUserData();
	zmqThread.join();
}
