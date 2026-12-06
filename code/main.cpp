
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <initializer_list>
#include <map>
#include <mutex>
#include <nlohmann/json.hpp>
#include <ostream>
#include <stdint.h>
#include <thread>
#include <tuple>
#include <vector>

#include "save_data.h"
#include "save_laz.h"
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
//! A chunk covers 5 s; saving it for longer than this means the Raspberry does not keep up.
constexpr std::chrono::seconds kSlowSave{4};
//! A lidar whose packet rate drops below this share of its usual rate is reported as DATA LOW.
constexpr double kDataLowRatio = 0.7;
//! The warning buzzer sounds once per this period while a warning lasts.
constexpr std::chrono::seconds kWarningBeepPeriod{20};

std::mutex problemsMutex;
std::string errorReason; //! Short reason of LIDAR_ERROR or USB_IO_ERROR, shown on the OLED
std::string lidarErrorReason; //! Why isLidarError was set
std::vector<std::string> activeWarnings; //! Problems that do not stop recording
std::string recordingDirectory; //! continuousScanning directory of this session, for the camera check
std::atomic<bool> saveSlow{false}; //! The last chunk took longer than kSlowSave to save

void setErrorReason(const std::string& reason)
{
	{
		std::lock_guard<std::mutex> lock(problemsMutex);
		if(errorReason == reason)
			return;
		errorReason = reason;
	}
	if(publisherPtr)
		publisherPtr->SetErrorReason(reason);
	if(!reason.empty())
		std::cerr << "Error reason: " << reason << std::endl;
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
		j["warnings"] = activeWarnings;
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

			// check for data flow
			bool isLidarDatFlow = false;
			for(int i = 0; i < 60; i++)
			{
				std::this_thread::sleep_for(1000ms);
				if(lidarClientPtr && lidarClientPtr->isDataFlowing())
				{
					isLidarDatFlow = true;
					break;
				}
			}
			if(!isLidarDatFlow)
			{
				std::cout << "Lidar data is not flowing, even after wait, going into failed mode" << std::endl;
				flagLidarError("NO LIDAR DATA");
			}
			// check if lidar
			if(device.operation.waitForLidarSync)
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
				app_state = device.operation.autostartRecording && !isLidarError ? States::STARTING_SCAN : States::IDLE;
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
			if(now - chunkStart > std::chrono::seconds(5) && app_state == States::SCANNING)
			{

				mandeye::gpioClientPtr->setLed(hardware::LED::LED_GPIO_COPY_DATA, true);

				chunkStart = std::chrono::steady_clock::now();

				const auto saveStart = std::chrono::steady_clock::now();
				const bool saved = saveChunk(retrieveChunk(false), continousScanDirectory, chunkNumber);
				saveSlow = std::chrono::steady_clock::now() - saveStart > kSlowSave;
				if(saved)
				{
					++chunkNumber;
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
			if(saveChunk(data, directory, chunkNumber))
			{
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

			stopScanDeadline = stopScanInitialDeadline + std::chrono::milliseconds(30000);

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
//! While a warning lasts the buzzer sounds 1 s every kWarningBeepPeriod.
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
	auto lastBeep = Clock::now() - kWarningBeepPeriod;
	std::vector<std::string> published;

	while(isRunning)
	{
		std::this_thread::sleep_for(500ms);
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
		if(recording && saveSlow)
			warnings.push_back("SAVE SLOW");
		if(mbPerSecond > 0 && fileSystemClientPtr && state != States::USB_IO_ERROR)
		{
			const float freeMb = fileSystemClientPtr->CheckAvailableSpace();
			if(freeMb >= 0 && (freeMb - kMinFreeMb) / mbPerSecond < std::chrono::duration<double>(kDriveLowTime).count())
				warnings.push_back("DRIVE LOW");
		}
		for(const auto& warning : cameraWarnings)
			warnings.push_back(warning);

		if(warnings != published)
		{
			published = warnings;
			{
				std::lock_guard<std::mutex> lock(problemsMutex);
				activeWarnings = warnings;
			}
			if(publisherPtr)
				publisherPtr->SetWarnings(warnings);
			for(const auto& warning : warnings)
				std::cerr << "Warning: " << warning << std::endl;
		}

		// Errors have their own continuous signal; WAIT_FOR_RESOURCES is still checking the lidars.
		const bool quiet = state == States::LIDAR_ERROR || state == States::USB_IO_ERROR || state == States::WAIT_FOR_RESOURCES;
		if(!warnings.empty() && !quiet && gpioClientPtr && !disableBuzzer && now - lastBeep >= kWarningBeepPeriod)
		{
			lastBeep = now;
			gpioClientPtr->beep({1000}); // blocks only this thread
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
	mandeye::gpioClientPtr->addButtonCallback(hardware::BUTTON::BUTTON_STOP_SCAN, "BUTTON_STOP_SCAN", mandeye::TriggerStopScan);
	mandeye::gpioClientPtr->addButtonCallback(
		hardware::BUTTON::BUTTON_CONTINOUS_SCANNING, "BUTTON_CONTINOUS_SCANNING", mandeye::TriggerContinousScanning);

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
