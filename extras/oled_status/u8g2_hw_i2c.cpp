#include <U8g2lib.h>

// I2C bus; the display is looked for at 0x3C and 0x3D
#define I2C_BUS 1
#define I2C_DEFAULT_ADDRESS 0x3c
// Check https://github.com/olikraus/u8g2/wiki/u8g2setupcpp for all supported devices
static U8G2_SSD1306_128X64_NONAME_F_HW_I2C u8g2(U8G2_R0, /* reset=*/
												U8X8_PIN_NONE);

#include "../utils/ExtrasUtils.h"
#include "../utils/I2cProbe.h"
#include <algorithm>
#include <cctype>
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
std::string continuousScanTarget;
std::string stopScanTarget;
int decimationStep{0}; // 0 until the controller has saved a LAZ
uint64_t pointsCount{0};
std::string errorReason;
std::string nextErrorReason;
std::vector<std::string> warnings;
double minFreeMb{0};
std::vector<std::string> screen; // menu or question lines from the controller, shown instead of the status
std::string settingsSummary;
bool settingsMenu{false};
} // namespace state

struct FileGroupStats
{
	std::string label;
	int count = 0;
	double megabytes = 0.0;
};

struct ScanStats
{
	int lazCount = 0;
	int lastLaz = -1; // number in the name of the newest lidarNNNN.laz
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

// "lidar0042.laz" -> 42, anything else -> -1
static int lazNumber(const fs::path& file)
{
	const std::string stem = file.stem().string();
	const std::string digits = stem.size() > 5 && stem.rfind("lidar", 0) == 0 ? stem.substr(5) : "";
	if(digits.empty() || digits.size() > 9 || !std::all_of(digits.begin(), digits.end(), [](unsigned char c) { return std::isdigit(c); }))
		return -1;
	return std::stoi(digits);
}

// The drive can disappear while it is scanned, so every filesystem call here reports errors instead of throwing.
static ScanStats scanDirectory(const std::string& path, bool withCameras)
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
			if(entry.path().extension() == ".laz")
			{
				stats.lazCount++;
				stats.lastLaz = std::max(stats.lastLaz, lazNumber(entry.path()));
			}
		}
		else if(withCameras && entry.is_directory(ec))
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
		{"LIDAR_ERROR", "LIDAR INIT ERROR"},
		{"USB_IO_ERROR", "USB DRIVE ERROR"},
	};
	const auto it = names.find(mode);
	return it != names.end() ? it->second : mode.substr(0, 21);
}

static bool isError(const std::string& mode)
{
	return mode == "LIDAR_ERROR" || mode == "USB_IO_ERROR";
}

// States of a continuous recording, from the button press until the last chunk is being saved.
static bool isRecording(const std::string& mode)
{
	return mode == "STARTING_SCAN" || mode == "SCANNING" || mode == "STOPPING_STAGE_1" || mode == "STOPPING_STAGE_2";
}

// hh.mm.ss
static std::string clockText(int64_t seconds)
{
	std::ostringstream s;
	s << std::setfill('0') << std::setw(2) << seconds / 3600 << '.' << std::setw(2) << seconds / 60 % 60 << '.' << std::setw(2) << seconds % 60;
	return s.str();
}

// Free space in at most 4 characters: 950M, 9.5G, 512G, 1.2T, 12T
static std::string sizeText(double bytes)
{
	std::ostringstream s;
	const double mb = bytes / (1024.0 * 1024.0);
	const double gb = mb / 1024.0;
	const double tb = gb / 1024.0;
	if(mb < 999.5)
		s << std::fixed << std::setprecision(0) << mb << 'M';
	else if(gb < 9.95)
		s << std::fixed << std::setprecision(1) << gb << 'G';
	else if(gb < 999.5)
		s << std::fixed << std::setprecision(0) << gb << 'G';
	else if(tb < 9.95)
		s << std::fixed << std::setprecision(1) << tb << 'T';
	else
		s << std::fixed << std::setprecision(0) << tb << 'T';
	return s.str();
}

void clientThread()
{
	namespace keys = mandeye::extras::keys;
	mandeye::extras::startZeroMQListener([](const nlohmann::json& j) {
		std::lock_guard<std::mutex> lck(state::stateMutex);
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
		if(j.contains(keys::ERROR_REASON))
			state::errorReason = j[keys::ERROR_REASON].get<std::string>();
		if(j.contains(keys::NEXT_ERROR_REASON))
			state::nextErrorReason = j[keys::NEXT_ERROR_REASON].get<std::string>();
		if(j.contains(keys::WARNINGS))
			state::warnings = j[keys::WARNINGS].get<std::vector<std::string>>();
		if(j.contains(keys::MIN_FREE_MB))
			state::minFreeMb = j[keys::MIN_FREE_MB].get<double>();
		if(j.contains(keys::SCREEN))
			state::screen = j[keys::SCREEN].get<std::vector<std::string>>();
		if(j.contains(keys::SETTINGS))
			state::settingsSummary = j[keys::SETTINGS].get<std::string>();
		if(j.contains(keys::SETTINGS_MENU))
			state::settingsMenu = j[keys::SETTINGS_MENU].get<bool>();
	});
}

int main(void)
{
	std::thread zmqThread(clientThread);
	// GPIO chip doesn't matter for hardware I2C
	u8g2.initI2cHw(I2C_BUS);
	int address = mandeye::extras::findOledAddress(I2C_BUS);
	if(address == 0)
		address = I2C_DEFAULT_ADDRESS;
	u8g2.setI2CAddress(address * 2);
	u8g2.begin();
	u8g2.setFont(u8g2_font_6x10_tr);

	// Five lines of the 6x10 font fit on 64 pixels.
	constexpr int LINE_H = 12;
	constexpr int Y0 = 10;
	// The remaining time is shown once the write rate has been measured this long.
	constexpr auto RATE_MIN_TIME = std::chrono::seconds(30);

	using Clock = std::chrono::steady_clock;
	std::string lastMode;
	auto modeSince = Clock::now();
	bool recording = false;
	auto recordingStart = Clock::now();
	int64_t recordingSeconds = 0; // stays on the panel after the recording ends
	double freeAtStart = -1;
	double bytesPerSecond = 0; // write rate of the current or last recording, 0 = unknown
	// Waits a second, or less when the menu opens, closes or changes, so it follows the buttons at once.
	auto waitForChange = [](const std::vector<std::string>& shown) {
		for(int i = 0; i < 10; ++i)
		{
			std::this_thread::sleep_for(std::chrono::milliseconds(100));
			std::lock_guard<std::mutex> lck(state::stateMutex);
			if(state::screen != shown)
				return;
		}
	};

	for(;;)
	{
		std::string mode, continuousPath, stopScanPath, errorReason, nextErrorReason, settingsSummary;
		std::vector<std::string> warnings, screen;
		bool settingsMenu;
		int decimation;
		uint64_t points;
		double minFreeMb;
		{
			std::lock_guard<std::mutex> lck(state::stateMutex);
			mode = state::modeName;
			continuousPath = state::continuousScanTarget;
			stopScanPath = state::stopScanTarget;
			decimation = state::decimationStep;
			points = state::pointsCount;
			errorReason = state::errorReason;
			nextErrorReason = state::nextErrorReason;
			warnings = state::warnings;
			minFreeMb = state::minFreeMb;
			screen = state::screen;
			settingsSummary = state::settingsSummary;
			settingsMenu = state::settingsMenu;
		}

		// The settings menu or a question from the controller takes the whole panel.
		if(!screen.empty())
		{
			u8g2.clearBuffer();
			int y = Y0;
			for(size_t i = 0; i < screen.size() && i < 5; ++i)
			{
				u8g2.drawStr(1, y, screen[i].substr(0, 21).c_str());
				y += LINE_H;
			}
			u8g2.sendBuffer();
			waitForChange(screen);
			continue;
		}

		const auto now = Clock::now();
		// Texts that share a line are shown in turn, each for kTurnSeconds.
		constexpr int64_t kTurnSeconds = 3;
		const int64_t turn = std::chrono::duration_cast<std::chrono::seconds>(now.time_since_epoch()).count() / kTurnSeconds;
		if(mode != lastMode)
		{
			lastMode = mode;
			modeSince = now;
		}

		// Free space on the recording drive
		double freeBytes = -1;
		{
			std::error_code ec;
			const auto space = fs::space(continuousPath.empty() ? stopScanPath : continuousPath, ec);
			if(!ec && !(continuousPath.empty() && stopScanPath.empty()))
				freeBytes = static_cast<double>(space.available);
		}

		// Recording time and the average write rate since the recording started
		if(isRecording(mode))
		{
			if(!recording)
			{
				recording = true;
				recordingStart = now;
				freeAtStart = freeBytes;
			}
			recordingSeconds = std::chrono::duration_cast<std::chrono::seconds>(now - recordingStart).count();
			if(now - recordingStart >= RATE_MIN_TIME && freeAtStart > 0 && freeBytes >= 0 && freeAtStart > freeBytes)
				bytesPerSecond = (freeAtStart - freeBytes) / std::chrono::duration<double>(now - recordingStart).count();
		}
		else
		{
			recording = false;
		}

		const ScanStats scan = scanDirectory(continuousPath, true);
		const ScanStats stopScans = scanDirectory(stopScanPath, false);

		std::ostringstream l1, l2, l3, l4;
		// Line 1: state; the stop scan shows how long it has been recording
		// Two errors at once: each in turn, numbered 1/2 and 2/2; the first is the one the scanner acts on.
		std::string shownMode = mode, shownReason = errorReason;
		if(isError(mode) && !nextErrorReason.empty())
		{
			const bool second = turn % 2 == 1;
			if(second)
			{
				shownMode = mode == "USB_IO_ERROR" ? "LIDAR_ERROR" : "USB_IO_ERROR";
				shownReason = nextErrorReason;
			}
			l1 << shortMode(shownMode) << (second ? " 2/2" : " 1/2");
		}
		else
			l1 << shortMode(mode);
		if(mode == "STOP_SCAN_IN_PROGRESS")
		{
			const auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(now - modeSince).count();
			l1 << ' ' << std::setfill('0') << std::setw(2) << elapsed / 60 << ':' << std::setw(2) << elapsed % 60;
		}
		// Line 2: the reason of an error, or T recording time, R time left on the drive, free space
		if(isError(mode))
		{
			l2 << shownReason;
		}
		else
		{
			l2 << 'T' << clockText(recordingSeconds) << ' ';
			const double usableBytes = freeBytes - minFreeMb * 1024.0 * 1024.0;
			if(bytesPerSecond > 0 && freeBytes >= 0)
			{
				const auto left = static_cast<int64_t>(std::max(0.0, usableBytes) / bytesPerSecond);
				if(left >= 100 * 3600)
					l2 << "R>99h ";
				else
					l2 << 'R' << clockText(left).substr(0, 5);
			}
			else
			{
				l2 << "R--.--";
			}
			l2 << ' ' << (freeBytes >= 0 ? sizeText(freeBytes) : "---");
		}
		// Line 3: number of the newest LAZ file of this recording session, and saved stop scans
		l3 << "LAZ:";
		if(scan.lastLaz >= 0)
			l3 << std::setfill('0') << std::setw(4) << scan.lastLaz;
		else
			l3 << '-';
		l3 << " SS:" << stopScans.lazCount;
		// Line 5: warnings and the cameras (file count/size in MB); several of them in turn
		std::ostringstream cameras;
		for(const auto* group : {&scan.cameras, &scan.leptons})
			for(const auto& g : *group)
				cameras << g.label << ':' << g.count << '/' << std::fixed << std::setprecision(0) << g.megabytes << "M ";
		std::vector<std::string> line5Items;
		for(const auto& warning : warnings)
			line5Items.push_back("!" + warning);
		if(!cameras.str().empty())
			line5Items.push_back(cameras.str());
		std::string l5 = line5Items.empty() ? std::string() : line5Items[static_cast<size_t>(turn) % line5Items.size()];
		// Line 4: while waiting the settings in short, and how to open the menu: on line 5 when that line
		// is free, otherwise in turn on line 4; else decimation step and point count of the last saved LAZ
		const bool waiting = mode == "IDLE" || mode == "STOPPED" || mode == "WAIT_FOR_RESOURCES";
		const bool menuHint = waiting && settingsMenu && mode != "WAIT_FOR_RESOURCES";
		const bool hintOnLine5 = menuHint && line5Items.empty();
		if(hintOnLine5)
			l5 = "BOTH BTNS: SETTINGS";
		if(menuHint && !hintOnLine5 && turn % 2 == 1)
			l4 << "BOTH BTNS: SETTINGS";
		else if(waiting && !settingsSummary.empty())
			l4 << settingsSummary;
		else if(decimation > 0)
			l4 << "DEC:" << decimation << " PTS:" << std::fixed << std::setprecision(2) << points / 1e6 << 'M';
		else
			l4 << "DEC:- PTS:-";

		const std::string lines[] = {l1.str(), l2.str(), l3.str(), l4.str(), l5};
		u8g2.clearBuffer();
		int y = Y0;
		for(const auto& line : lines)
		{
			u8g2.drawStr(1, y, line.substr(0, 21).c_str());
			y += LINE_H;
		}
		u8g2.sendBuffer();

		// Once a second is enough for a person; scanning the drive faster competes with the lidar writes.
		waitForChange(screen);
	}
	u8g2.doneI2c();
	u8g2.doneUserData();
	zmqThread.join();
}
