
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <initializer_list>
#include <iomanip>
#include <map>
#include <mutex>
#include <nlohmann/json.hpp>
#include <optional>
#include <ostream>
#include <sstream>
#include <stdint.h>
#include <thread>
#include <tuple>
#include <vector>

#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include "../extras/utils/I2cProbe.h"
#include "event_log.h"
#include "save_data.h"
#include "save_laz.h"
#include "settings.h"
#include "state.h"
#include <FileSystemClient.h>

#include "lidars/BaseLidarClient.h"
#include "lidars/LidarImplementations.h"

#include "compilation_constants.h"
#include "gnss.h"
#include "publisher.h"
#include <fstream>
#include <gpios.h>
#include <iostream>
#include <string>

#include "hardware_config/device_config.h"
#include <chrono>
#include <tracy/Tracy.hpp>

#define MANDEYE_LIVOX_LISTEN_IP "192.168.1.5"
#define DEFAULT_LIDAR_SDK "LIVOX_SDK2"
#define MANDEYE_REPO "/media/usb/"
#define MANDEYE_GPIO_SIM false
#define SERVER_PORT 8003

namespace utils
{
std::string getEnvString(const std::string& env, const std::string& def);
bool getEnvBool(const std::string& env, bool def);
} // namespace utils

namespace mandeye
{
std::atomic<bool> isRunning{true};
std::atomic<bool> isLidarError{false};
std::shared_ptr<BaseLidarClient> lidarClientPtr;
std::shared_ptr<GNSSClient> gnssClientPtr;

std::shared_ptr<FileSystemClient> fileSystemClientPtr;
std::shared_ptr<Publisher> publisherPtr;
std::mutex lastSaveMutex;
mandeye::LazStats lastFileSaveStats;
std::string lastSaveError;
std::mutex gestureMutex;
std::atomic<double> usbWriteSpeed10Mb = 0.0;
std::atomic<double> usbWriteSpeed1Mb = 0.0;

bool disableBuzzer = false;
std::string lidarSDKToUse;
hardware::DeviceConfig device;
std::atomic<mandeye::States> app_state{mandeye::States::WAIT_FOR_RESOURCES};

//! Below this free space the next file may not fit, so the drive counts as full: a recording stops
//! in an orderly way with its last file whole, and a new one cannot start.
constexpr float kMinFreeMb = 100.f;
//! Saving a chunk for longer than this share of its length means the Raspberry falls behind the lidars...
constexpr double kBehindRatio = 0.9;
//! ...and below this share for kCatchUpChunks chunks in a row it keeps up again with one step less.
constexpr double kCatchUpRatio = 0.45;
constexpr int kCatchUpChunks = 3;
//! Below this much free RAM the waiting data is reduced the same way.
constexpr long kMinAvailableMemoryMb = 400;
//! The most steps the decimation and the camera interval are raised by automatically.
constexpr int kMaxAutoLevel = 5;
//! The settings menu closes without saving after this long without a button press.
constexpr std::chrono::seconds kMenuTimeout{60};
//! A lidar whose packet rate drops below this share of its usual rate is reported as DATA LOW.
constexpr double kDataLowRatio = 0.7;
//! The warning buzzer sounds once per this period while a warning lasts.
constexpr std::chrono::seconds kWarningBeepPeriod{30};
constexpr int kWarningBeepMs = 1000; //! length of each warning beep and of the pause after it

std::mutex problemsMutex;
std::string errorReason; //! Short reason of LIDAR_ERROR or USB_IO_ERROR, shown on the OLED
std::string nextErrorReason; //! A second error waiting behind the shown one (the scanner shows one at a time)
std::string lidarErrorReason; //! Why isLidarError was set
std::vector<std::string> activeWarnings; //! Problems that do not stop recording
std::string recordingDirectory; //! continuousScanning directory of this session, for the camera check
EventLog eventLog; //! LOG.txt on the recording drive

std::mutex settingsMutex;
Settings currentSettings; //! as in MANDEYE_CONFIG.txt on the recording drive
std::atomic<bool> settingsProblem{false}; //! the file had values that are not allowed
std::atomic<bool> displayPresent{false}; //! an OLED answers on I2C, so the settings menu can be used
//! Steps by which the decimation and the camera interval are raised while the Raspberry falls behind.
std::atomic<int> autoLevel{0};
std::atomic<bool> lidarCountChecked{false}; //! the lidars have been counted after start
std::atomic<int> acceptedLidarCount{-1}; //! fewer lidars accepted by the operator on the display, until power off

Settings getSettings()
{
	std::lock_guard<std::mutex> lock(settingsMutex);
	return currentSettings;
}

//! The reason of a second error (the OLED shows both in turn); empty when there is none.
void setNextErrorReason(const std::string& reason)
{
	std::string previous;
	{
		std::lock_guard<std::mutex> lock(problemsMutex);
		if(nextErrorReason == reason)
			return;
		previous = nextErrorReason;
		nextErrorReason = reason;
	}
	if(publisherPtr)
		publisherPtr->SetNextErrorReason(reason);
	if(!reason.empty())
		eventLog.add("ERROR", reason + " (waiting behind the shown error)");
	else
		eventLog.add("CLEARED", previous + " (waiting behind the shown error)");
}

void setErrorReason(const std::string& reason)
{
	std::string previous;
	{
		std::lock_guard<std::mutex> lock(problemsMutex);
		if(errorReason == reason)
			return;
		previous = errorReason;
		errorReason = reason;
	}
	if(publisherPtr)
		publisherPtr->SetErrorReason(reason);
	if(!reason.empty())
	{
		std::cerr << "Error reason: " << reason << std::endl;
		eventLog.add("ERROR", reason);
	}
	else
	{
		eventLog.add("CLEARED", previous);
	}
}

//! Marks the lidar as failed; the first reason is kept.
void flagLidarError(const std::string& reason)
{
	{
		std::lock_guard<std::mutex> lock(problemsMutex);
		if(lidarErrorReason.empty())
			lidarErrorReason = reason;
	}
	isLidarError.store(true);
}

std::string getLidarErrorReason()
{
	std::lock_guard<std::mutex> lock(problemsMutex);
	return lidarErrorReason;
}

bool isDriveFull()
{
	const float freeMb = fileSystemClientPtr ? fileSystemClientPtr->CheckAvailableSpace() : -1.f;
	return freeMb >= 0 && freeMb < kMinFreeMb;
}

using json = nlohmann::json;

std::filesystem::path repositoryFile(const std::string& name)
{
	return std::filesystem::path(fileSystemClientPtr ? fileSystemClientPtr->GetRepository() : std::string(MANDEYE_REPO)) / name;
}

//! The drive is mounted and writable, so files go to it and not to the SD card.
bool driveReady()
{
	std::string reason;
	return fileSystemClientPtr && fileSystemClientPtr->IsRecordingDriveReady(reason);
}

//! The decimation in use: the setting, raised by level steps while the Raspberry falls behind.
int effectiveDecimation(const Settings& s, int level)
{
	return settings::stepUp(settings::kDecimations, s.decimation, level);
}
int effectiveDecimation(const Settings& s)
{
	return effectiveDecimation(s, autoLevel);
}

//! The camera interval in use: the setting, raised by level steps while the Raspberry falls behind.
int effectiveCameraIntervalMs(const Settings& s, int level)
{
	return settings::stepUp(settings::kCameraIntervalsMs, s.cameraIntervalMs, level);
}
int effectiveCameraIntervalMs(const Settings& s)
{
	return effectiveCameraIntervalMs(s, autoLevel);
}

void publishSettings()
{
	const Settings s = getSettings();
	if(publisherPtr)
	{
		publisherPtr->SetSettingsInfo(settings::summary(s), displayPresent);
		publisherPtr->SetCameraIntervalMs(effectiveCameraIntervalMs(s));
	}
}

//! MANDEYE_CONFIG.txt rules the photo interval, so rateMs in each cam*_config.json is set to match it.
void writeCameraConfigs(int intervalMs)
{
	namespace fs = std::filesystem;
	const std::string suffix = "_config.json";
	std::error_code ec;
	for(fs::directory_iterator it(repositoryFile(""), ec), end; !ec && it != end; it.increment(ec))
	{
		const std::string name = it->path().filename().string();
		if(name.rfind("cam", 0) != 0 || name.size() <= suffix.size() || name.compare(name.size() - suffix.size(), suffix.size(), suffix) != 0)
			continue;
		try
		{
			json config = json::parse(std::ifstream(it->path()));
			if(!config.is_object())
				continue;
			if(config.contains("rateMs") && config["rateMs"].is_number_integer() && config["rateMs"].get<int>() == intervalMs)
				continue;
			config["rateMs"] = intervalMs;
			std::ofstream out(it->path());
			out << config.dump(4);
			std::cout << "Set rateMs " << intervalMs << " in " << it->path() << std::endl;
		}
		catch(const std::exception& e)
		{
			std::cerr << it->path() << ": " << e.what() << std::endl;
		}
	}
}

void applySettings(const Settings& s)
{
	{
		std::lock_guard<std::mutex> lock(settingsMutex);
		currentSettings = s;
	}
	publishSettings();
}

//! Reads MANDEYE_CONFIG.txt, or writes it with the defaults; called each time the drive becomes ready.
void loadSettings()
{
	const auto result = settings::load(repositoryFile(settings::kFileName));
	if(result.created)
		eventLog.add("SETTINGS", std::string(settings::kFileName) + " created with the default values");
	for(const auto& problem : result.problems)
		eventLog.add("SETTINGS", problem + " is not an allowed value, the default is used");
	settingsProblem = !result.problems.empty();
	applySettings(result.settings);
	std::cout << "Settings: " << settings::summary(result.settings) << std::endl;
	writeCameraConfigs(result.settings.cameraIntervalMs);
}

//! Uses the settings and writes them to the drive; without the drive they last until it is back.
bool saveSettings(const Settings& s, const std::string& why)
{
	std::string error = "no recording drive";
	const bool saved = driveReady() && settings::save(repositoryFile(settings::kFileName), s, error);
	applySettings(s);
	if(saved)
	{
		settingsProblem = false;
		writeCameraConfigs(s.cameraIntervalMs);
		eventLog.add("SETTINGS", why + ": " + settings::summary(s));
	}
	else
	{
		eventLog.add("SETTINGS", why + ", NOT SAVED (" + error + "): " + settings::summary(s));
	}
	return saved;
}

//! More lidars found than LIDAR COUNT says: the file is corrected, there is nothing wrong.
void correctLidarCount(int detected)
{
	Settings s = getSettings();
	const auto& allowed = settings::kLidarCounts;
	if(detected <= s.lidarCount || std::find(allowed.begin(), allowed.end(), detected) == allowed.end())
		return;
	const int old = s.lidarCount;
	s.lidarCount = detected;
	saveSettings(s, "found " + std::to_string(detected) + " lidars, LIDAR COUNT " + std::to_string(old) + " -> " + std::to_string(detected));
}

//! The settings menu and the lidar count question, drawn by the OLED from the lines published here.
struct Ui
{
	bool menuOpen{false};
	int cursor{0};
	Settings edited;
	std::chrono::steady_clock::time_point lastPress;
	bool promptOpen{false};
	int promptDetected{0};
	int promptExpected{0};
};
std::mutex uiMutex;
Ui ui;
constexpr int kMenuItems = 7;
constexpr size_t kPanelWidth = 21; // characters per OLED line

//! "> FILE LENGTH:    10s": two columns for the cursor, the name, the value at the end of the line
std::string menuLine(bool selected, const std::string& name, const std::string& value)
{
	std::string line = std::string(selected ? "> " : "  ") + name;
	line += line.size() + value.size() < kPanelWidth ? std::string(kPanelWidth - line.size() - value.size(), ' ') : std::string(" ");
	return line + value;
}

//! Called with uiMutex held.
std::vector<std::string> screenLines(const Ui& u)
{
	if(u.promptOpen)
	{
		const std::string with = u.promptDetected == 0 ? "TO WORK WITH NO LIDAR" : "TO RECORD WITH " + std::to_string(u.promptDetected);
		return {"LIDAR COUNT ERROR",
				"CONFIG: " + std::to_string(u.promptExpected) + " FOUND: " + std::to_string(u.promptDetected),
				"PRESS ANY BUTTON",
				with,
				"(UNTIL POWER OFF)"};
	}
	if(!u.menuOpen)
		return {};
	const Settings& s = u.edited;
	const std::pair<std::string, std::string> items[kMenuItems] = {
		{"FILE LENGTH:", std::to_string(s.fileLengthS) + "s"},
		{"STOP SCAN TIME:", std::to_string(s.stopScanS) + "s"},
		{"DECIMATION:", std::to_string(s.decimation)},
		{"CAMERA INSTALLED:", std::to_string(s.cameraInstalled)},
		{"CAM. INTERVAL:", settings::secondsText(s.cameraIntervalMs)},
		{"LIDAR COUNT:", std::to_string(s.lidarCount)},
		{"SAVE & EXIT", ""},
	};
	// Five lines fit on the panel; the list scrolls with the cursor.
	const int top = std::max(0, u.cursor - 4);
	std::vector<std::string> lines;
	for(int i = top; i < top + 5 && i < kMenuItems; ++i)
		lines.push_back(menuLine(i == u.cursor, items[i].first, items[i].second));
	return lines;
}

void publishScreen()
{
	std::vector<std::string> lines;
	{
		std::lock_guard<std::mutex> lock(uiMutex);
		lines = screenLines(ui);
	}
	if(publisherPtr)
		publisherPtr->SetScreen(lines);
}

void changeMenuValue(Ui& u)
{
	Settings& s = u.edited;
	switch(u.cursor)
	{
	case 0:
		s.fileLengthS = settings::nextValue(settings::kFileLengthsS, s.fileLengthS);
		break;
	case 1:
		s.stopScanS = settings::nextValue(settings::kStopScansS, s.stopScanS);
		break;
	case 2:
		s.decimation = settings::nextValue(settings::kDecimations, s.decimation);
		break;
	case 3:
		s.cameraInstalled = settings::nextValue(settings::kCameraInstalled, s.cameraInstalled);
		break;
	case 4:
		s.cameraIntervalMs = settings::nextValue(settings::kCameraIntervalsMs, s.cameraIntervalMs);
		break;
	case 5:
		s.lidarCount = settings::nextValue(settings::kLidarCounts, s.lidarCount);
		break;
	default:
		break;
	}
}

//! Fewer lidars than LIDAR COUNT: with a display the operator is asked, without one it is a warning.
void openLidarCountPrompt(int detected, int expected)
{
	{
		std::lock_guard<std::mutex> lock(uiMutex);
		ui.promptOpen = true;
		ui.promptDetected = detected;
		ui.promptExpected = expected;
	}
	publishScreen();
}

//! The camera program opens its page (port 8004 for camera 0) only once its camera has started.
bool cameraProgramAnswers(uint16_t port = 8004)
{
	const int fd = socket(AF_INET, SOCK_STREAM, 0);
	if(fd < 0)
		return false;
	sockaddr_in address{};
	address.sin_family = AF_INET;
	address.sin_port = htons(port);
	address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	const bool answers = connect(fd, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) == 0;
	close(fd);
	return answers;
}

double readCpuTemperature()
{
	std::ifstream f("/sys/class/thermal/thermal_zone0/temp");
	if(!f.is_open())
		return -1.0;
	int millideg = 0;
	f >> millideg;
	return millideg / 1000.0;
}

struct MemInfo
{
	long total_mb = 0;
	long available_mb = 0;
	long swap_total_mb = 0;
	long swap_free_mb = 0;
};

MemInfo readMemInfo()
{
	MemInfo info;
	std::ifstream f("/proc/meminfo");
	if(!f.is_open())
		return info;
	std::string key;
	long value = 0;
	std::string unit;
	while(f >> key >> value)
	{
		f >> unit; // kB
		if(key == "MemTotal:")
			info.total_mb = value / 1024;
		else if(key == "MemAvailable:")
			info.available_mb = value / 1024;
		else if(key == "SwapTotal:")
			info.swap_total_mb = value / 1024;
		else if(key == "SwapFree:")
			info.swap_free_mb = value / 1024;
	}
	return info;
}

std::string produceReport(bool reportUSB = true, const LazStats* saving = nullptr)
{
	json j;
	j["name"] = "Mandeye";
	j["hash"] = GIT_HASH;
	j["version"] = MANDEYE_VERSION;
	j["hardware"] = device.name;
	j["device_config_path"] = device.path;
	j["device_config"] = device.document;
	j["arch"] = SYSTEM_ARCH;
	j["lidar_sdk"] = lidarSDKToUse;
	j["buzzer"] = !disableBuzzer;

	j["cpu_temp_c"] = readCpuTemperature();
	const auto mem = readMemInfo();
	j["mem_total_mb"] = mem.total_mb;
	j["mem_available_mb"] = mem.available_mb;
	j["mem_used_mb"] = mem.total_mb - mem.available_mb;
	j["swap_total_mb"] = mem.swap_total_mb;
	j["swap_used_mb"] = mem.swap_total_mb - mem.swap_free_mb;
	if(lidarClientPtr)
	{
		j["lidar"] = lidarClientPtr->produceStatus();
	}
	else
	{
		j["lidar"] = {};
	}

	if(gpioClientPtr)
	{
		j["gpio"] = gpioClientPtr->produceStatus();
	}
	j["fs_benchmark"]["write_speed_10mb"] = std::round(usbWriteSpeed10Mb * 100) / 100.0;
	j["fs_benchmark"]["write_speed_1mb"] = std::round(usbWriteSpeed1Mb * 100) / 100.0;

	if(fileSystemClientPtr && reportUSB)
	{
		j["fs"] = fileSystemClientPtr->produceStatus();
	}
	if(gnssClientPtr)
	{
		j["gnss"] = gnssClientPtr->produceStatus();
	}
	else
	{
		j["gnss"] = {};
	}

	{
		std::lock_guard<std::mutex> lock(lastSaveMutex);
		j["state"] = StatesToString.at(app_state);
		j["lastLazStatus"] = (saving ? *saving : lastFileSaveStats).produceStatus();
		j["lastSaveError"] = lastSaveError;
	}
	{
		std::lock_guard<std::mutex> lock(problemsMutex);
		j["errorReason"] = errorReason;
		j["nextErrorReason"] = nextErrorReason;
		j["warnings"] = activeWarnings;
	}
	{
		const Settings s = getSettings();
		j["settings"] = {{"file_length_s", s.fileLengthS},
						 {"stop_scan_s", s.stopScanS},
						 {"decimation", s.decimation},
						 {"camera_installed", s.cameraInstalled},
						 {"camera_interval_ms", s.cameraIntervalMs},
						 {"lidar_count", s.lidarCount},
						 {"auto_level", autoLevel.load()},
						 {"display", displayPresent.load()}};
	}

	std::ostringstream s;
	s << std::setw(4) << j;
	return s.str();
}

bool StartScan()
{
	std::lock_guard<std::mutex> lock(gestureMutex);
	if(app_state == States::IDLE || app_state == States::STOPPED)
	{
		app_state = States::STARTING_SCAN;
		return true;
	}
	return false;
}
bool StopScan()
{
	std::lock_guard<std::mutex> lock(gestureMutex);
	if(app_state == States::SCANNING)
	{
		app_state = States::STOPPING;
		return true;
	}
	return false;
}

using namespace std::chrono_literals;

bool TriggerStopScan()
{
	std::lock_guard<std::mutex> lock(gestureMutex);
	if(app_state == States::IDLE || app_state == States::STOPPED)
	{
		app_state = States::STARTING_STOP_SCAN;
		return true;
	}
	return false;
}

std::chrono::steady_clock::time_point stoppingStage1StartDeadline;
std::chrono::steady_clock::time_point stoppingStage1StartDeadlineChangeLed;
std::chrono::steady_clock::time_point stoppingStage2StartDeadline;
std::chrono::steady_clock::time_point stoppingStage2StartDeadlineChangeLed;

bool TriggerContinousScanning()
{
	std::lock_guard<std::mutex> lock(gestureMutex);
	if(app_state == States::IDLE || app_state == States::STOPPED)
	{

		// intiliaze duration count
		if(lidarClientPtr)
		{
			lidarClientPtr->initializeDuration();
		}

		app_state = States::STARTING_SCAN;
		return true;
	}
	else if(app_state == States::SCANNING)
	{
		if(device.operation.stopPresses == 1)
		{
			app_state = States::STOPPING;
			return true;
		}
		app_state = States::STOPPING_STAGE_1;
		//stoppingStage1Start = std::chrono::steady_clock::now();
		stoppingStage1StartDeadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(2000);

		stoppingStage1StartDeadlineChangeLed = std::chrono::steady_clock::now() + std::chrono::milliseconds(100);

		return true;
	}
	else if(app_state == States::STOPPING_STAGE_1)
	{

		const auto now = std::chrono::steady_clock::now();

		if(now < stoppingStage1StartDeadline)
		{
			//stoppingStage2Start = std::chrono::steady_clock::now();
			stoppingStage2StartDeadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(2000);

			stoppingStage2StartDeadlineChangeLed = std::chrono::steady_clock::now() + std::chrono::milliseconds(25);

			app_state = States::STOPPING_STAGE_2;
		}

		return true;
	}
	else if(app_state == States::STOPPING_STAGE_2)
	{
		const auto now = std::chrono::steady_clock::now();
		if(now < stoppingStage2StartDeadline)
		{
			app_state = States::STOPPING;
		}
		return true;
	}
	return false;
}

//! While the scanner waits (IDLE), or shows the menu or a question, a button acts when it is released,
//! so pressing the second button while holding the first means "both" without starting a scan first.
//! While recording a press acts at once, as before.
namespace buttons
{
std::mutex mutex;
bool held[2]{};
bool consumed[2]{}; //!< the press already acted at once
bool both{false};
int index(hardware::BUTTON button)
{
	return button == hardware::BUTTON::BUTTON_STOP_SCAN ? 0 : 1;
}
} // namespace buttons

bool isWaiting(States state)
{
	return state == States::IDLE || state == States::STOPPED;
}

bool actsOnRelease()
{
	{
		std::lock_guard<std::mutex> lock(uiMutex);
		if(ui.menuOpen || ui.promptOpen)
			return true;
	}
	return isWaiting(app_state);
}

void scanButton(hardware::BUTTON button)
{
	if(button == hardware::BUTTON::BUTTON_STOP_SCAN)
		TriggerStopScan();
	else
		TriggerContinousScanning();
}

//! In the menu the stop scan button moves to the next line and the continuous scanning button changes its value.
void releasedButton(hardware::BUTTON button, bool both)
{
	std::string accepted;
	bool save = false;
	bool scan = false;
	Settings toSave;
	{
		std::lock_guard<std::mutex> lock(uiMutex);
		ui.lastPress = std::chrono::steady_clock::now();
		if(ui.promptOpen)
		{
			ui.promptOpen = false;
			acceptedLidarCount = ui.promptDetected;
			accepted =
				"operator accepted " + std::to_string(ui.promptDetected) + " of " + std::to_string(ui.promptExpected) + " lidars until power off";
		}
		else if(ui.menuOpen)
		{
			if(both)
				ui.menuOpen = false; // leave without saving
			else if(button == hardware::BUTTON::BUTTON_STOP_SCAN)
				ui.cursor = (ui.cursor + 1) % kMenuItems;
			else if(ui.cursor == kMenuItems - 1)
			{
				ui.menuOpen = false;
				toSave = ui.edited;
				save = true;
			}
			else
				changeMenuValue(ui);
		}
		else if(both)
		{
			// Without a display nobody would see the menu, so both buttons do nothing.
			if(displayPresent && isWaiting(app_state))
			{
				ui.menuOpen = true;
				ui.cursor = 0;
				ui.edited = getSettings();
			}
		}
		else
		{
			scan = true;
		}
	}
	if(!accepted.empty())
		eventLog.add("LIDARS", accepted);
	if(save && toSave != getSettings())
		saveSettings(toSave, "changed in the menu");
	publishScreen();
	if(scan)
		scanButton(button);
}

void onButtonPress(hardware::BUTTON button)
{
	const int i = buttons::index(button);
	const int other = 1 - i;
	{
		std::lock_guard<std::mutex> lock(buttons::mutex);
		buttons::held[i] = true;
		if(buttons::held[other] && !buttons::consumed[other])
		{
			buttons::both = true;
			return;
		}
		if(actsOnRelease())
			return;
		buttons::consumed[i] = true;
	}
	scanButton(button);
}

void onButtonRelease(hardware::BUTTON button)
{
	const int i = buttons::index(button);
	const int other = 1 - i;
	bool both = false;
	{
		std::lock_guard<std::mutex> lock(buttons::mutex);
		buttons::held[i] = false;
		if(buttons::consumed[i])
		{
			buttons::consumed[i] = false;
			return;
		}
		if(buttons::both)
		{
			if(buttons::held[other])
				return; // the action comes when the second button is released too
			buttons::both = false;
			both = true;
		}
	}
	releasedButton(button, both);
}

//! Closes the menu after kMenuTimeout without a press, or when a recording started another way (web panel).
void uiTick()
{
	bool changed = false;
	{
		std::lock_guard<std::mutex> lock(uiMutex);
		const States state = app_state;
		if(ui.menuOpen && (!isWaiting(state) || std::chrono::steady_clock::now() - ui.lastPress > kMenuTimeout))
		{
			ui.menuOpen = false;
			changed = true;
		}
		if(ui.promptOpen && !isWaiting(state) && state != States::WAIT_FOR_RESOURCES)
		{
			ui.promptOpen = false;
			changed = true;
		}
	}
	if(changed)
		publishScreen();
}

void stopLogging()
{
	lidarClientPtr->stopLog();
	if(gnssClientPtr)
		gnssClientPtr->stopLog();
}

ScanChunk retrieveChunk(bool finishing)
{
	ScanChunk data;
	std::tie(data.points, data.imu) = lidarClientPtr->retrieveData();
	if(gnssClientPtr)
	{
		data.gnss = gnssClientPtr->retrieveData();
		if(!finishing)
			data.gnssRaw = gnssClientPtr->retrieveRawData();
	}
	if(finishing)
		stopLogging();
	data.lidars = lidarClientPtr->getSerialNumberToLidarIdMapping();
	return data;
}

bool saveChunk(const ScanChunk& data, const std::string& directory, int chunk)
{
	// Working without a lidar (development): the cameras still save photos, there is no LAZ to write.
	if(data.lidars.empty() && (!data.points || data.points->empty()) && lidarClientPtr && lidarClientPtr->detectedLidarCount() == 0)
		return true;
	try
	{
		auto stats = saveScanData(data, directory, chunk, [](const LazStats& stats) { return produceReport(false, &stats); });
		if(publisherPtr)
			publisherPtr->SetLastLaz(stats.m_decimationStep, stats.m_pointsCount);
		std::lock_guard<std::mutex> lock(lastSaveMutex);
		lastFileSaveStats = std::move(stats);
	}
	catch(const std::exception& e)
	{
		std::scoped_lock lock(gestureMutex, lastSaveMutex);
		lastSaveError = e.what();
		lastFileSaveStats = LazStats{};
		app_state = States::USB_IO_ERROR;
		std::cerr << "Scan write failed: " << lastSaveError << std::endl;
		setErrorReason(isDriveFull() ? "DRIVE FULL" : "WRITE FAILED");
		return false;
	}
	if(device.operation.beepOnLaz && !disableBuzzer)
		gpioClientPtr->beep({50, 100, 50, 100});
	return true;
}

void stateWatcher()
{
	using namespace std::chrono_literals;
	std::chrono::steady_clock::time_point chunkStart = std::chrono::steady_clock::now();
	std::chrono::steady_clock::time_point stopScanDeadline = std::chrono::steady_clock::now();
	std::chrono::steady_clock::time_point stopScanInitialDeadline = std::chrono::steady_clock::now();
	States oldState = States::IDLE;
	Settings recordingSettings; // settings of the recording or stop scan in progress
	int catchUpChunks = 0; // chunks in a row saved well within their length
	std::string continousScanDirectory;
	std::string stopScanDirectory;
	int chunkNumber{0};

	// The controller starts without the recording drive and signals USB_IO_ERROR until one is mounted,
	// so an operator always gets LED/buzzer feedback instead of a silent scanner.
	bool benchmarked = false;
	// USB_IO_ERROR resumes by itself only when the drive was missing or full; a write error on a drive
	// with free space keeps USB_IO_ERROR until the operator checks the drive and restarts.
	bool waitingForDrive = false;
	// Returns a short reason when the drive cannot take a recording, empty when it can.
	auto driveProblem = [&]() -> std::string {
		std::string reason, shortReason;
		if(!fileSystemClientPtr)
			return "NO DRIVE";
		if(!fileSystemClientPtr->IsRecordingDriveReady(reason, &shortReason))
		{
			std::cerr << "Recording drive not ready: " << reason << std::endl;
			return shortReason;
		}
		if(isDriveFull())
		{
			std::cerr << "Recording drive has less than " << kMinFreeMb << " MB free" << std::endl;
			return "DRIVE FULL";
		}
		return "";
	};
	auto prepareStorage = [&]() {
		if(const auto problem = driveProblem(); !problem.empty())
		{
			setErrorReason(problem);
			waitingForDrive = true;
			return false;
		}
		int id_manifest = 0;
		stopScanDirectory.clear();
		continousScanDirectory.clear();
		if(!fileSystemClientPtr->CreateDirectoryForStopScans(stopScanDirectory, id_manifest) || stopScanDirectory.empty() ||
		   !fileSystemClientPtr->CreateDirectoryForContinousScanning(continousScanDirectory, id_manifest))
		{
			setErrorReason("CANNOT WRITE");
			return false;
		}
		chunkNumber = 0;
		if(device.operation.benchmarkUsb && !benchmarked)
		{
			std::cout << "Benchmarking write speed" << std::endl;
			mandeye::usbWriteSpeed10Mb = fileSystemClientPtr->BenchmarkWriteSpeed("benchmark10.bin", 10);
			mandeye::usbWriteSpeed1Mb = fileSystemClientPtr->BenchmarkWriteSpeed("benchmark1.bin", 1);
			std::cout << "Benchmarking write speed done" << std::endl;
			benchmarked = true;
		}
		if(mandeye::publisherPtr)
		{
			mandeye::publisherPtr->SetWorkingDirectory(stopScanDirectory, continousScanDirectory);
		}
		{
			std::lock_guard<std::mutex> lock(problemsMutex);
			recordingDirectory = continousScanDirectory;
		}
		loadSettings();
		eventLog.flush();
		return true;
	};
	// Returns true while waiting for a drive that was missing or full.
	auto checkDrive = [&]() {
		if(!waitingForDrive)
		{
			if(const auto problem = driveProblem(); !problem.empty())
			{
				setErrorReason(problem);
				waitingForDrive = true;
			}
		}
		return waitingForDrive;
	};
	if(!prepareStorage())
	{
		app_state = States::USB_IO_ERROR;
	}
	bool stoppingForFullDrive = false;
	// Errors: buzzer and the given LEDs 1 s on, 1 s off, for as long as the error lasts.
	auto errorSignal = [&](std::initializer_list<hardware::LED> leds) {
		for(auto led : {hardware::LED::LED_GPIO_STOP_SCAN, hardware::LED::LED_GPIO_COPY_DATA, hardware::LED::LED_GPIO_CONTINOUS_SCANNING})
			mandeye::gpioClientPtr->setLed(led, std::find(leds.begin(), leds.end(), led) != leds.end());
		if(!disableBuzzer)
			mandeye::gpioClientPtr->beep({1000});
		else
			std::this_thread::sleep_for(1000ms);
		mandeye::gpioClientPtr->setLed(hardware::LED::LED_GPIO_STOP_SCAN, false);
		mandeye::gpioClientPtr->setLed(hardware::LED::LED_GPIO_COPY_DATA, false);
		mandeye::gpioClientPtr->setLed(hardware::LED::LED_GPIO_CONTINOUS_SCANNING, false);
		std::this_thread::sleep_for(1000ms);
	};
	bool resourcesChecked = false;
	auto lastDriveCheck = std::chrono::steady_clock::now();
	auto lastNextErrorCheck = std::chrono::steady_clock::now() - std::chrono::seconds(5);

	unsigned usbErrorObservations = 0;
	while(isRunning)
	{
		if(mandeye::publisherPtr)
		{
			mandeye::publisherPtr->SetMode(StatesToString.at(app_state));
		}
		if(oldState != app_state)
		{
			std::cout << "State transtion from " << StatesToString.at(oldState) << " to " << StatesToString.at(app_state) << std::endl;
		}
		oldState = app_state;

		// The state holds one error; a second one is published so the OLED shows both in turn, and LOG.txt names it.
		if(app_state == States::LIDAR_ERROR)
		{
			if(const auto now = std::chrono::steady_clock::now(); now - lastNextErrorCheck >= std::chrono::seconds(5))
			{
				lastNextErrorCheck = now;
				setNextErrorReason(driveProblem());
			}
		}
		else if(app_state == States::USB_IO_ERROR)
		{
			setNextErrorReason(isLidarError ? getLidarErrorReason() : std::string());
		}
		else
		{
			setNextErrorReason("");
		}

		if(app_state == States::LIDAR_ERROR)
		{
			if(mandeye::gpioClientPtr)
			{
				errorSignal({hardware::LED::LED_GPIO_STOP_SCAN, hardware::LED::LED_GPIO_CONTINOUS_SCANNING});
				std::cout << "app_state == States::LIDAR_ERROR" << std::endl;
			}
		}
		if(app_state == States::USB_IO_ERROR)
		{
			if(device.operation.restartOnUsbError && ++usbErrorObservations >= 3)
			{
				std::cerr << "USB_IO_ERROR on three observations; restarting controller" << std::endl;
				std::_Exit(EXIT_FAILURE);
			}
			if(mandeye::gpioClientPtr)
			{
				errorSignal({hardware::LED::LED_GPIO_COPY_DATA});
				std::cout << "app_state == States::USB_IO_ERROR" << std::endl;
			}
			// Resume by itself once a missing or full drive is replaced (fstab mounts it on insertion).
			if(checkDrive() && prepareStorage())
			{
				std::cout << "Recording drive ready, leaving USB_IO_ERROR" << std::endl;
				waitingForDrive = false;
				setErrorReason("");
				usbErrorObservations = 0;
				lastDriveCheck = std::chrono::steady_clock::now();
				app_state = resourcesChecked ? States::IDLE : States::WAIT_FOR_RESOURCES;
				if(resourcesChecked && mandeye::gpioClientPtr && !disableBuzzer)
				{
					mandeye::gpioClientPtr->beep({100, 50, 100, 50, 100, 50, 100, 50, 100, 50, 100, 50});
				}
			}
		}
		else if(app_state == States::WAIT_FOR_RESOURCES)
		{
			if(!disableBuzzer)
			{
				mandeye::gpioClientPtr->beep({10}); // One very short beep to show that we are alive
			}
			std::this_thread::sleep_for(100ms);

			// Wait up to 60 s for data, and for as many lidars as LIDAR COUNT says. A lidar takes a while
			// to start, so lidars still missing are not reported earlier. Clients that cannot count
			// lidars only wait for data.
			const int expectedLidars = getSettings().lidarCount;
			std::optional<int> detectedLidars;
			bool isLidarDatFlow = false;
			std::optional<std::chrono::steady_clock::time_point> enoughSince;
			for(int i = 0; i < 600; i++)
			{
				std::this_thread::sleep_for(100ms);
				const bool flowing = lidarClientPtr && lidarClientPtr->isDataFlowing();
				detectedLidars = lidarClientPtr ? lidarClientPtr->detectedLidarCount() : std::nullopt;
				if(!detectedLidars)
				{
					if(flowing)
					{
						isLidarDatFlow = true;
						break;
					}
					continue;
				}
				if(flowing && *detectedLidars >= expectedLidars)
				{
					// A few seconds more, in case one more lidar than expected answers.
					const auto now = std::chrono::steady_clock::now();
					if(!enoughSince)
						enoughSince = now;
					if(now - *enoughSince >= 3s)
						break;
				}
			}
			if(lidarClientPtr)
				detectedLidars = lidarClientPtr->detectedLidarCount();
			isLidarDatFlow = isLidarDatFlow || (lidarClientPtr && lidarClientPtr->isDataFlowing());
			const bool noLidar = detectedLidars && *detectedLidars == 0;
			// No lidar at all is not an error: the scanner can be used without one, e.g. for development.
			if(!isLidarDatFlow && !noLidar)
			{
				std::cout << "Lidar data is not flowing, even after wait, going into failed mode" << std::endl;
				flagLidarError("NO LIDAR DATA");
			}
			if(detectedLidars)
			{
				std::cout << "Lidars found: " << *detectedLidars << ", LIDAR COUNT: " << expectedLidars << std::endl;
				if(*detectedLidars > expectedLidars)
					correctLidarCount(*detectedLidars);
				else if(*detectedLidars < expectedLidars)
				{
					eventLog.add("LIDARS", "found " + std::to_string(*detectedLidars) + " of " + std::to_string(expectedLidars));
					if(displayPresent)
						openLidarCountPrompt(*detectedLidars, expectedLidars);
				}
			}
			lidarCountChecked = true;
			// check if lidar
			if(device.operation.waitForLidarSync && !noLidar)
			{
				bool isLidarSynced = false;
				for(int i = 0; i < 60; i++)
				{
					std::this_thread::sleep_for(1000ms);
					if(lidarClientPtr && lidarClientPtr->isSynced())
					{
						isLidarSynced = true;
						break;
					}
				}
				if(!isLidarSynced)
				{
					std::cout << "Lidar not synced even after waiting, going into failed mode " << std::endl;
					flagLidarError("NO TIME SYNC");
				}
			}

			resourcesChecked = true;
			if(mandeye::gpioClientPtr && mandeye::fileSystemClientPtr)
			{
				// Consume autostart once, on the initial transition out of WAIT_FOR_RESOURCES.
				bool asking = false;
				{
					std::lock_guard<std::mutex> lock(uiMutex);
					asking = ui.promptOpen;
				}
				app_state = device.operation.autostartRecording && !isLidarError && !asking ? States::STARTING_SCAN : States::IDLE;
				// play hello beep
				if(!disableBuzzer)
				{
					mandeye::gpioClientPtr->beep({100, 50, 100, 50, 100, 50, 100, 50, 100, 50, 100, 50}); // beep, beep, beeeeeep
				}
			}
			if(mandeye::publisherPtr)
			{
				mandeye::publisherPtr->SetWorkingDirectory(stopScanDirectory, continousScanDirectory);
			}
		}
		else if(app_state == States::IDLE)
		{
			if(isLidarError)
			{
				setErrorReason(getLidarErrorReason());
				app_state = States::LIDAR_ERROR;
			}
			if(gpioClientPtr)
			{
				mandeye::gpioClientPtr->setLed(hardware::LED::LED_GPIO_STOP_SCAN, false);
				mandeye::gpioClientPtr->setLed(hardware::LED::LED_GPIO_COPY_DATA, false);
				mandeye::gpioClientPtr->setLed(hardware::LED::LED_GPIO_CONTINOUS_SCANNING, false);
			}
			// A drive pulled while idle would otherwise go unnoticed until the next recording fails.
			const auto now = std::chrono::steady_clock::now();
			if(app_state == States::IDLE && now - lastDriveCheck > 2s)
			{
				lastDriveCheck = now;
				if(checkDrive())
				{
					app_state = States::USB_IO_ERROR;
				}
			}
			std::this_thread::sleep_for(100ms);
		}
		else if(app_state == States::STARTING_SCAN)
		{
			//chunksInExperiment = 0;
			if(gpioClientPtr)
			{
				mandeye::gpioClientPtr->setLed(hardware::LED::LED_GPIO_STOP_SCAN, false);
				mandeye::gpioClientPtr->setLed(hardware::LED::LED_GPIO_COPY_DATA, false);
				mandeye::gpioClientPtr->setLed(hardware::LED::LED_GPIO_CONTINOUS_SCANNING, true);
				std::this_thread::sleep_for(100ms);
				mandeye::gpioClientPtr->setLed(hardware::LED::LED_GPIO_CONTINOUS_SCANNING, false);
				std::this_thread::sleep_for(100ms);
				mandeye::gpioClientPtr->setLed(hardware::LED::LED_GPIO_CONTINOUS_SCANNING, true);
				std::this_thread::sleep_for(100ms);
				mandeye::gpioClientPtr->setLed(hardware::LED::LED_GPIO_CONTINOUS_SCANNING, false);
				std::this_thread::sleep_for(100ms);
			}

			if(lidarClientPtr)
			{
				recordingSettings = getSettings();
				autoLevel = 0;
				catchUpChunks = 0;
				publishSettings();
				eventLog.setPosition(continousScanDirectory, chunkNumber);
				eventLog.add("START", "continuous scanning, " + settings::summary(recordingSettings));
				// The settings of this recording, beside its files, for processing later.
				std::ostringstream copyName;
				copyName << "MANDEYE_CONFIG_from_lidar" << std::setfill('0') << std::setw(4) << chunkNumber << ".txt";
				std::error_code ec;
				std::filesystem::copy_file(repositoryFile(settings::kFileName),
										   std::filesystem::path(continousScanDirectory) / copyName.str(),
										   std::filesystem::copy_options::overwrite_existing,
										   ec);
				lidarClientPtr->startLog();
				if(gnssClientPtr)
				{
					gnssClientPtr->startLog();
				}
				app_state = States::SCANNING;
			}
			// create directory
			//if(!fileSystemClientPtr->CreateDirectoryForExperiment(continousScanDirectory)){
			//	app_state = States::USB_IO_ERROR;
			//}
			chunkStart = std::chrono::steady_clock::now();
		}
		else if(app_state == States::SCANNING || app_state == States::STOPPING_STAGE_1 || app_state == States::STOPPING_STAGE_2)
		{
			if(gpioClientPtr)
			{
				if(app_state == States::SCANNING)
				{
					mandeye::gpioClientPtr->setLed(hardware::LED::LED_GPIO_CONTINOUS_SCANNING, true);
				}
			}

			const auto now = std::chrono::steady_clock::now();
			if(now - chunkStart > std::chrono::seconds(60))
			{
				mandeye::gpioClientPtr->setLed(hardware::LED::LED_GPIO_CONTINOUS_SCANNING, false);
				std::this_thread::sleep_for(1000ms);
				mandeye::gpioClientPtr->setLed(hardware::LED::LED_GPIO_CONTINOUS_SCANNING, true);
				std::this_thread::sleep_for(1000ms);
			}
			if(now - chunkStart > std::chrono::seconds(600))
			{
				mandeye::gpioClientPtr->setLed(hardware::LED::LED_GPIO_CONTINOUS_SCANNING, false);
				std::this_thread::sleep_for(100ms);
				mandeye::gpioClientPtr->setLed(hardware::LED::LED_GPIO_CONTINOUS_SCANNING, true);
				std::this_thread::sleep_for(100ms);
			}
			const auto fileLength = std::chrono::seconds(recordingSettings.fileLengthS);
			if(now - chunkStart > fileLength && app_state == States::SCANNING)
			{

				mandeye::gpioClientPtr->setLed(hardware::LED::LED_GPIO_COPY_DATA, true);

				chunkStart = std::chrono::steady_clock::now();

				const auto saveStart = std::chrono::steady_clock::now();
				auto chunk = retrieveChunk(false);
				chunk.decimation = effectiveDecimation(recordingSettings);
				const bool saved = saveChunk(chunk, continousScanDirectory, chunkNumber);
				const double saveShare = std::chrono::duration<double>(std::chrono::steady_clock::now() - saveStart) / fileLength;
				if(saved)
				{
					++chunkNumber;
					eventLog.setPosition(continousScanDirectory, chunkNumber);
					// Saving slower than the lidars record, or running out of RAM, makes the waiting data grow
					// until the Raspberry fails. Raise the decimation and the camera interval a step, and step
					// back towards the settings once it keeps up again: the problem may be brief.
					const auto memory = readMemInfo();
					const bool lowMemory = memory.total_mb > 0 && memory.available_mb < kMinAvailableMemoryMb;
					const int level = autoLevel;
					if(saveShare > kBehindRatio || lowMemory)
					{
						catchUpChunks = 0;
						if(level < kMaxAutoLevel)
							autoLevel = level + 1;
					}
					else if(saveShare < kCatchUpRatio && level > 0 && ++catchUpChunks >= kCatchUpChunks)
					{
						catchUpChunks = 0;
						autoLevel = level - 1;
					}
					else if(saveShare >= kCatchUpRatio)
					{
						catchUpChunks = 0;
					}
					const int newLevel = autoLevel;
					if(newLevel != level)
					{
						const auto& s = recordingSettings;
						const std::string why = newLevel < level ? "keeping up again" : lowMemory ? "low memory" : "saving falls behind";
						eventLog.add("AUTO",
									 why + ", DEC " + std::to_string(effectiveDecimation(s, level)) + "->" +
										 std::to_string(effectiveDecimation(s, newLevel)) + ", CAM " +
										 settings::secondsText(effectiveCameraIntervalMs(s, level)) + "->" +
										 settings::secondsText(effectiveCameraIntervalMs(s, newLevel)));
						publishSettings();
					}
					// Stop in an orderly way while the last chunk still fits, instead of failing mid-write.
					if(isDriveFull())
					{
						std::cerr << "Recording drive is full, stopping the recording" << std::endl;
						std::lock_guard<std::mutex> lock(gestureMutex);
						stoppingForFullDrive = true;
						app_state = States::STOPPING;
					}
				}
				else
					stopLogging();
				mandeye::gpioClientPtr->setLed(hardware::LED::LED_GPIO_COPY_DATA, false);
			}

			{
				std::lock_guard<std::mutex> lock(gestureMutex);
				if(app_state == States::STOPPING_STAGE_1)
				{
					std::cout << "app_state == States::STOPPING_STAGE_1" << std::endl;

					const auto now = std::chrono::steady_clock::now();

					if(now > stoppingStage1StartDeadlineChangeLed)
					{
						static bool led_1 = true;

						mandeye::gpioClientPtr->setLed(hardware::LED::LED_GPIO_CONTINOUS_SCANNING, led_1);

						led_1 = !led_1;

						stoppingStage1StartDeadlineChangeLed = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
					}

					if(now > stoppingStage1StartDeadline)
					{
						app_state = States::SCANNING;
					}
				}

				if(app_state == States::STOPPING_STAGE_2)
				{
					std::cout << "app_state == States::STOPPING_STAGE_2" << std::endl;

					const auto now = std::chrono::steady_clock::now();

					if(now > stoppingStage2StartDeadlineChangeLed)
					{
						static bool led_2 = true;

						mandeye::gpioClientPtr->setLed(hardware::LED::LED_GPIO_CONTINOUS_SCANNING, led_2);

						led_2 = !led_2;

						stoppingStage2StartDeadlineChangeLed = std::chrono::steady_clock::now() + std::chrono::milliseconds(250);
					}

					if(now > stoppingStage2StartDeadline)
					{
						app_state = States::SCANNING;
					}
				}
			}
			std::this_thread::sleep_for(20ms);
		}
		else if(app_state == States::STOPPING || app_state == States::STOPING_STOP_SCAN)
		{
			const bool stationary = app_state == States::STOPING_STOP_SCAN;
			mandeye::gpioClientPtr->setLed(hardware::LED::LED_GPIO_COPY_DATA, true);
			auto data = retrieveChunk(true);
			data.stationary = stationary;
			data.decimation = effectiveDecimation(recordingSettings);
			if(!stationary)
			{
				for(int i = 0; i < 20; i++)
				{
					mandeye::gpioClientPtr->setLed(hardware::LED::LED_GPIO_CONTINOUS_SCANNING, true);
					std::this_thread::sleep_for(50ms);
					mandeye::gpioClientPtr->setLed(hardware::LED::LED_GPIO_CONTINOUS_SCANNING, false);
					std::this_thread::sleep_for(50ms);
				}
				mandeye::gpioClientPtr->setLed(hardware::LED::LED_GPIO_CONTINOUS_SCANNING, true);
			}
			const auto& directory = stationary ? stopScanDirectory : continousScanDirectory;
			const bool saved = saveChunk(data, directory, chunkNumber);
			// The automatic reduction lasts only while recording; the cameras go back to the setting.
			autoLevel = 0;
			publishSettings();
			if(saved)
			{
				eventLog.add("STOP", stationary ? "stop scan" : "continuous scanning");
				eventLog.clearPosition();
				++chunkNumber;
				mandeye::gpioClientPtr->setLed(hardware::LED::LED_GPIO_COPY_DATA, false);
				mandeye::gpioClientPtr->setLed(hardware::LED::LED_GPIO_STOP_SCAN, false);
				app_state = States::IDLE;
				if(stoppingForFullDrive)
				{
					stoppingForFullDrive = false;
					waitingForDrive = true;
					setErrorReason("DRIVE FULL");
					app_state = States::USB_IO_ERROR;
				}
			}
		}
		else if(app_state == States::STARTING_STOP_SCAN)
		{
			if(gpioClientPtr)
			{
				mandeye::gpioClientPtr->setLed(hardware::LED::LED_GPIO_STOP_SCAN, false);
				mandeye::gpioClientPtr->setLed(hardware::LED::LED_GPIO_COPY_DATA, false);
				mandeye::gpioClientPtr->setLed(hardware::LED::LED_GPIO_CONTINOUS_SCANNING, false);
			}
			//if (stopScanDirectory.empty() && fileSystemClientPtr)
			//{
			//	if(!fileSystemClientPtr->CreateDirectoryForStopScans(stopScanDirectory)){
			//		app_state = States::USB_IO_ERROR;
			//	}
			//}
			//if(stopScanDirectory.empty()){
			//	app_state = States::USB_IO_ERROR;
			//}

			stopScanInitialDeadline = std::chrono::steady_clock::now();
			stopScanInitialDeadline += std::chrono::milliseconds(5000);

			recordingSettings = getSettings();
			stopScanDeadline = stopScanInitialDeadline + std::chrono::seconds(recordingSettings.stopScanS);
			eventLog.setPosition(stopScanDirectory, chunkNumber);
			eventLog.add("START", "stop scan " + std::to_string(recordingSettings.stopScanS) + "s");

			app_state = States::STOP_SCAN_IN_INITIAL_PROGRESS;
		}
		else if(app_state == States::STOP_SCAN_IN_INITIAL_PROGRESS)
		{
			const auto now = std::chrono::steady_clock::now();

			if(now < stopScanInitialDeadline)
			{
				mandeye::gpioClientPtr->setLed(hardware::LED::LED_GPIO_STOP_SCAN, false);
				std::this_thread::sleep_for(100ms);
				mandeye::gpioClientPtr->setLed(hardware::LED::LED_GPIO_STOP_SCAN, true);
				std::this_thread::sleep_for(100ms);
			}
			else
			{
				if(lidarClientPtr)
				{
					mandeye::gpioClientPtr->setLed(hardware::LED::LED_GPIO_STOP_SCAN, true);
					lidarClientPtr->startLog();
				}
				if(gnssClientPtr)
				{
					gnssClientPtr->startLog();
				}
				app_state = States::STOP_SCAN_IN_PROGRESS;
			}
		}
		else if(app_state == States::STOP_SCAN_IN_PROGRESS)
		{
			const auto now = std::chrono::steady_clock::now();
			if(now > stopScanDeadline)
			{
				app_state = States::STOPING_STOP_SCAN;
			}
		}
	}
}

//! Watches the scanner while it runs and keeps the list of warnings: problems that do not stop recording.
//! While warnings last the buzzer sounds one 1 s beep per warning every kWarningBeepPeriod.
void healthWatcher()
{
	using namespace std::chrono_literals;
	using Clock = std::chrono::steady_clock;
	namespace fs = std::filesystem;
	constexpr auto kWindow = 5s; // lidar rates, drive and cameras are checked this often
	constexpr double kHotC = 80.0; // PI HOT from this CPU temperature...
	constexpr double kCoolC = 75.0; // ...until it falls below this one
	constexpr double kMaxClockSpread = 0.05; // s; synchronized lidars differ by about a millisecond
	constexpr auto kDriveLowTime = 15min;
	constexpr auto kRateMinTime = 30s; // the drive write rate is measured over at least this time
	constexpr auto kCameraSilence = 15s;
	constexpr auto kCameraStartTime = 90s; // the camera service waits 20 s, then starts its camera

	std::map<uint16_t, uint64_t> lastCounters;
	std::map<uint16_t, double> usualRate; // packets per second, the best seen for each lidar
	std::map<uint16_t, int> lowWindows; // consecutive windows below kDataLowRatio
	std::vector<std::string> rateWarnings;
	auto lastSample = Clock::now();
	int unsyncedChecks = 0;
	bool piHot = false;
	bool recording = false;
	auto recordingStart = Clock::now();
	float freeAtStartMb = -1;
	double mbPerSecond = 0; // drive write rate of the current or last recording, 0 = unknown
	std::map<std::string, std::pair<size_t, Clock::time_point>> cameraFiles; // per CAMERA_* dir: files, when it last grew
	std::vector<std::string> cameraWarnings;
	const auto watchStart = Clock::now();
	int cameraMisses = 0; // consecutive windows without the camera program
	auto lastBeep = Clock::now() - kWarningBeepPeriod;
	std::vector<std::string> published;

	while(isRunning)
	{
		std::this_thread::sleep_for(500ms);
		uiTick();
		eventLog.flush(); // lines that waited for the drive
		const auto now = Clock::now();
		const States state = app_state;
		const bool recordingNow = state == States::SCANNING || state == States::STOPPING_STAGE_1 || state == States::STOPPING_STAGE_2;
		if(recordingNow && !recording)
		{
			recordingStart = now;
			freeAtStartMb = fileSystemClientPtr ? fileSystemClientPtr->CheckAvailableSpace() : -1.f;
			cameraFiles.clear();
		}
		recording = recordingNow;

		if(now - lastSample >= kWindow)
		{
			const double seconds = std::chrono::duration<double>(now - lastSample).count();
			lastSample = now;

			// CAMERA INSTALLED: a camera found sets it to 1; with 1 and no camera, NO CAMERA (after the
			// camera service had time to start, and for three windows in a row, as it restarts on failure).
			if(cameraProgramAnswers())
			{
				cameraMisses = 0;
				Settings s = getSettings();
				if(!s.cameraInstalled)
				{
					s.cameraInstalled = 1;
					saveSettings(s, "camera found, CAMERA INSTALLED 0 -> 1");
				}
			}
			else if(now - watchStart > kCameraStartTime)
			{
				++cameraMisses;
			}

			// A lidar sends packets at a fixed rate whatever it sees, so a lower rate means lost data.
			const auto counters = lidarClientPtr ? lidarClientPtr->getPacketCounters() : std::map<uint16_t, uint64_t>{};
			rateWarnings.clear();
			for(const auto& [id, count] : counters)
			{
				const auto previous = lastCounters.find(id);
				if(previous == lastCounters.end() || count < previous->second)
					continue;
				const double rate = double(count - previous->second) / seconds;
				double& usual = usualRate[id];
				usual = std::max(usual, rate);
				const std::string lidar = "LIDAR " + std::to_string(id);
				if(rate == 0 && usual > 0)
					rateWarnings.push_back(lidar + " NO DATA");
				// Two windows in a row, so one slow moment of the Raspberry does not raise a warning.
				else if(rate < kDataLowRatio * usual && ++lowWindows[id] >= 2)
					rateWarnings.push_back(lidar + " DATA LOW");
				if(rate >= kDataLowRatio * usual)
					lowWindows[id] = 0;
			}
			lastCounters = counters;

			// Drive write rate of this recording: lidars, cameras and anything else written meanwhile
			if(recording && fileSystemClientPtr && now - recordingStart >= kRateMinTime)
			{
				const float freeMb = fileSystemClientPtr->CheckAvailableSpace();
				if(freeAtStartMb > 0 && freeMb >= 0 && freeMb < freeAtStartMb)
					mbPerSecond = (freeAtStartMb - freeMb) / std::chrono::duration<double>(now - recordingStart).count();
			}

			// A camera that saved photos in this recording and stopped
			cameraWarnings.clear();
			if(recording)
			{
				std::string directory;
				{
					std::lock_guard<std::mutex> lock(problemsMutex);
					directory = recordingDirectory;
				}
				std::error_code ec;
				for(fs::directory_iterator it(directory, ec), end; !ec && it != end; it.increment(ec))
				{
					const std::string name = it->path().filename().string();
					std::error_code ecType;
					if(name.rfind("CAMERA_", 0) != 0 || !it->is_directory(ecType))
						continue;
					size_t files = 0;
					std::error_code ecCount;
					for(fs::directory_iterator file(it->path(), ecCount), fileEnd; !ecCount && file != fileEnd; file.increment(ecCount))
						++files;
					const auto [entry, added] = cameraFiles.try_emplace(name, files, now);
					auto& [lastCount, lastGrowth] = entry->second;
					if(files != lastCount)
					{
						lastCount = files;
						lastGrowth = now;
					}
					else if(now - lastGrowth >= kCameraSilence)
					{
						cameraWarnings.push_back("CAM " + name.substr(7) + " STOPPED");
					}
				}
			}
		}

		std::vector<std::string> warnings = rateWarnings;
		if(lidarClientPtr)
		{
			for(const auto& warning : lidarClientPtr->getHealthWarnings())
				warnings.push_back(warning);
			// Ten checks in a row (5 s), so one late packet does not raise a warning.
			const auto spread = lidarClientPtr->getClockSpread();
			unsyncedChecks = spread && *spread > kMaxClockSpread ? unsyncedChecks + 1 : 0;
			if(unsyncedChecks >= 10)
				warnings.push_back("LIDARS NOT SYNCED");
		}
		const double cpuC = readCpuTemperature();
		if(cpuC >= kHotC)
			piHot = true;
		else if(cpuC < kCoolC)
			piHot = false;
		if(piHot)
			warnings.push_back("PI HOT");
		// The decimation and the camera interval were raised because saving fell behind
		if(recording && autoLevel > 0)
			warnings.push_back("BUFFER FULL DEC:" + std::to_string(effectiveDecimation(getSettings())));
		if(settingsProblem)
			warnings.push_back("SETTINGS ERROR");
		// Shown, but without the buzzer: problems the operator has already accepted on the display.
		std::vector<std::string> silent;
		if(lidarCountChecked && lidarClientPtr)
		{
			if(const auto detected = lidarClientPtr->detectedLidarCount())
			{
				const int expected = getSettings().lidarCount;
				if(*detected > expected)
					correctLidarCount(*detected); // a lidar that started late
				else if(*detected < expected)
				{
					const std::string text = "LIDARS " + std::to_string(*detected) + " OF " + std::to_string(expected);
					(acceptedLidarCount == *detected ? silent : warnings).push_back(text);
				}
			}
		}
		if(mbPerSecond > 0 && fileSystemClientPtr && state != States::USB_IO_ERROR)
		{
			const float freeMb = fileSystemClientPtr->CheckAvailableSpace();
			if(freeMb >= 0 && (freeMb - kMinFreeMb) / mbPerSecond < std::chrono::duration<double>(kDriveLowTime).count())
				warnings.push_back("DRIVE LOW");
		}
		for(const auto& warning : cameraWarnings)
			warnings.push_back(warning);
		if(cameraMisses >= 3 && getSettings().cameraInstalled)
			warnings.push_back("NO CAMERA");

		std::vector<std::string> shown = warnings;
		shown.insert(shown.end(), silent.begin(), silent.end());
		if(shown != published)
		{
			for(const auto& warning : shown)
				if(std::find(published.begin(), published.end(), warning) == published.end())
					eventLog.add("WARNING", warning);
			for(const auto& warning : published)
				if(std::find(shown.begin(), shown.end(), warning) == shown.end())
					eventLog.add("CLEARED", warning);
			published = shown;
			{
				std::lock_guard<std::mutex> lock(problemsMutex);
				activeWarnings = shown;
			}
			if(publisherPtr)
				publisherPtr->SetWarnings(shown);
		}

		// Errors have their own continuous signal; WAIT_FOR_RESOURCES is still checking the lidars.
		const bool quiet = state == States::LIDAR_ERROR || state == States::USB_IO_ERROR || state == States::WAIT_FOR_RESOURCES;
		if(!warnings.empty() && !quiet && gpioClientPtr && !disableBuzzer && now - lastBeep >= kWarningBeepPeriod)
		{
			lastBeep = now;
			// One beep per warning, so that the count is known without a display.
			std::vector<int> pattern;
			for(size_t i = 0; i < warnings.size(); ++i)
			{
				pattern.push_back(kWarningBeepMs); // on
				pattern.push_back(kWarningBeepMs); // off
			}
			gpioClientPtr->beep(pattern); // blocks only this thread
		}
	}
}
} // namespace mandeye

namespace utils
{
std::string getEnvString(const std::string& env, const std::string& def)
{
	const char* env_p = std::getenv(env.c_str());
	if(env_p == nullptr)
	{
		return def;
	}
	return std::string{env_p};
}

bool getEnvBool(const std::string& env, bool def)
{
	const char* env_p = std::getenv(env.c_str());
	if(env_p == nullptr)
	{
		return def;
	}
	if(strcmp("1", env_p) == 0 || strcmp("true", env_p) == 0)
	{
		return true;
	}
	return false;
}
} // namespace utils

#include "web_page.h"
#include <pistache/endpoint.h>
using namespace Pistache;

struct PistacheServerHandler : public Http::Handler
{
	HTTP_PROTOTYPE(PistacheServerHandler)
	void onRequest(const Http::Request& request, Http::ResponseWriter writer) override
	{
		if(request.resource() == "/status" || request.resource() == "/json/status")
		{
			std::string p = mandeye::produceReport(false);
			writer.send(Http::Code::Ok, p);
			return;
		}
		if(request.resource() == "/status_full" || request.resource() == "/json/status_full")
		{
			std::string p = mandeye::produceReport();
			writer.send(Http::Code::Ok, p);
			return;
		}
		else if(request.resource() == "/jquery.js")
		{
			writer.send(Http::Code::Ok, gJQUERYData);
			return;
		}
		else if(request.resource() == "/trig/start_bag")
		{
			mandeye::StartScan();
			writer.send(Http::Code::Ok, "");
			return;
		}
		else if(request.resource() == "/trig/stop_bag")
		{
			mandeye::StopScan();
			writer.send(Http::Code::Ok, "");
			return;
		}
		else if(request.resource() == "/trig/stopscan")
		{
			mandeye::TriggerStopScan();
			writer.send(Http::Code::Ok, "");
			return;
		}
		writer.send(Http::Code::Ok, gINDEX_HTMData);
	}
};

int main(int argc, char** argv)
try
{
	using namespace std::chrono_literals;
	const bool validate = argc >= 2 && std::string(argv[1]) == "--validate-config";
	if(argc > 3 || (argc > 1 && !validate))
		throw std::runtime_error("Usage: control_program [--validate-config [PATH]]");
	mandeye::device = hardware::readDeviceConfig(argc == 3 ? argv[2] : hardware::DeviceConfigPath);
	if(validate)
	{
		std::cout << mandeye::device.document.dump(2) << std::endl;
		return 0;
	}

	std::cout << "program: " << argv[0] << " " << MANDEYE_VERSION << " " << GIT_HASH << " " << mandeye::device.name << std::endl;
	mandeye::disableBuzzer = utils::getEnvBool("MANDEYE_DISABLE_BUZZER", false) || !mandeye::device.leds.count(hardware::LED::BUZZER);
	mandeye::fileSystemClientPtr = std::make_shared<mandeye::FileSystemClient>(utils::getEnvString("MANDEYE_REPO", MANDEYE_REPO));
	const auto acquisition = mandeye::fileSystemClientPtr->GetConfig();
	mandeye::lidarSDKToUse = utils::getEnvString("MANDEYE_LIDAR_SDK", DEFAULT_LIDAR_SDK);
	if(acquisition.contains("lidar_sdk"))
	{
		if(!acquisition.at("lidar_sdk").is_string())
			throw std::runtime_error("mandeye_config.json: /lidar_sdk: expected a string");
		mandeye::lidarSDKToUse = acquisition.at("lidar_sdk").get<std::string>();
	}
	std::cout << "Lidar SDK: " << mandeye::lidarSDKToUse << std::endl;
	mandeye::lidarClientPtr = mandeye::createLidarClient(mandeye::lidarSDKToUse, acquisition);
	if(!mandeye::lidarClientPtr)
		throw std::runtime_error("Could not create " + mandeye::lidarSDKToUse + " lidar client");
	const bool sim = utils::getEnvBool("MANDEYE_GPIO_SIM", MANDEYE_GPIO_SIM);
	mandeye::gpioClientPtr = std::make_shared<mandeye::GpioClient>(mandeye::device, sim);
	if(!mandeye::lidarClientPtr->startListener(utils::getEnvString("MANDEYE_LIVOX_LISTEN_IP", MANDEYE_LIVOX_LISTEN_IP)))
		mandeye::flagLidarError("SDK/NETWORK FAIL");

	if(mandeye::device.gnss)
	{
		const auto& gnss = *mandeye::device.gnss;
		mandeye::gnssClientPtr = std::make_shared<mandeye::GNSSClient>();
		mandeye::gnssClientPtr->SetTimeStampProvider(mandeye::lidarClientPtr);
		mandeye::gnssClientPtr->setDataCallback([](const minmea_sentence_gga& gga) {
			if(gga.fix_quality > 0 && gga.satellites_tracked > 5 && !mandeye::disableBuzzer)
				mandeye::gpioClientPtr->beep({10});
		});
		mandeye::gnssClientPtr->startListener(gnss.uart, static_cast<LibSerial::BaudRate>(hardware::serialSpeed(gnss.baud)));
	}
	mandeye::publisherPtr = std::make_shared<mandeye::Publisher>(mandeye::lidarClientPtr);
	mandeye::publisherPtr->SetMinFreeMb(mandeye::kMinFreeMb);
	// Without a display the settings menu would be invisible, so it is offered only with one.
	if(const int address = mandeye::extras::findOledAddress(1))
	{
		mandeye::displayPresent = true;
		std::cout << "Display found on I2C at 0x" << std::hex << address << std::dec << std::endl;
	}
	mandeye::eventLog.setTarget(mandeye::repositoryFile(mandeye::EventLog::kFileName), mandeye::driveReady);
	mandeye::publishSettings();

	for(int i = 0; i < 3; i++)
	{
		for(auto led : {hardware::LED::LED_GPIO_STOP_SCAN, hardware::LED::LED_GPIO_CONTINOUS_SCANNING, hardware::LED::LED_GPIO_COPY_DATA})
		{
			mandeye::gpioClientPtr->setLed(led, true);
			std::this_thread::sleep_for(100ms);
			mandeye::gpioClientPtr->setLed(led, false);
			std::this_thread::sleep_for(100ms);
		}
	}
	for(const auto button : {hardware::BUTTON::BUTTON_STOP_SCAN, hardware::BUTTON::BUTTON_CONTINOUS_SCANNING})
	{
		mandeye::gpioClientPtr->addButtonCallback(button, "SCAN_PRESS", [button]() { mandeye::onButtonPress(button); });
		mandeye::gpioClientPtr->addButtonReleaseCallback(button, "SCAN_RELEASE", [button]() { mandeye::onButtonRelease(button); });
	}

	Address addr(Ipv4::any(), SERVER_PORT);
	Http::Endpoint server(addr);
	server.init(Http::Endpoint::options().threads(1).flags(Tcp::Options::ReuseAddr));
	server.setHandler(Http::make_handler<PistacheServerHandler>());
	server.serveThreaded();
	std::thread thStateMachine(mandeye::stateWatcher);
	std::thread thHealth(mandeye::healthWatcher);
#ifdef TRACY_ENABLE
	std::thread thProfile([]() {
		while(mandeye::isRunning)
		{
			std::this_thread::sleep_for(100ms);
			const auto bufferSize = mandeye::lidarClientPtr->GetBufferSize();
			TracyPlot("bufferSize", double(bufferSize) / 1e6);
		}
	});
#endif

	while(mandeye::isRunning)
	{
		using namespace std::chrono_literals;
		std::this_thread::sleep_for(1000ms);
		char ch = std::getchar();
		if(ch == 'q')
		{
			mandeye::isRunning.store(false);
		}
		std::cout << "Press q -> quit, s -> start scan , e -> end scan" << std::endl;

		if(ch == 's')
		{
			if(mandeye::StartScan())
			{
				std::cout << "start scan success!" << std::endl;
			}
		}
		else if(ch == 'e')
		{
			if(mandeye::StopScan())
			{
				std::cout << "stop scan success!" << std::endl;
			}
		}
	}

	server.shutdown();
	thStateMachine.join();
	thHealth.join();
#ifdef TRACY_ENABLE
	thProfile.join();
#endif
	return 0;
}
catch(const std::exception& e)
{
	std::cerr << e.what() << std::endl;
	return 1;
}
