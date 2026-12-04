
#include <chrono>
#include <nlohmann/json.hpp>
#include <ostream>
#include <stdint.h>
#include <thread>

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
mandeye::LazStats lastFileSaveStats; // updated by savePointcloudData return value
std::atomic<double> usbWriteSpeed10Mb = 0.0;
std::atomic<double> usbWriteSpeed1Mb = 0.0;

bool disableBuzzer = false;
std::string lidarSDKToUse;
hardware::DeviceConfig device;
std::atomic<mandeye::States> app_state{mandeye::States::WAIT_FOR_RESOURCES};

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

std::string produceReport(bool reportUSB = true)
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
	j["state"] = StatesToString.at(app_state);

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
		j["lastLazStatus"] = lastFileSaveStats.produceStatus();
	}

	std::ostringstream s;
	s << std::setw(4) << j;
	return s.str();
}

bool StartScan()
{
	if(app_state == States::IDLE || app_state == States::STOPPED)
	{
		app_state = States::STARTING_SCAN;
		return true;
	}
	return false;
}
bool StopScan()
{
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
	if(app_state == States::IDLE || app_state == States::STOPPED)
	{
		app_state = States::STARTING_STOP_SCAN;
		return true;
	}
	return false;
}

std::mutex gestureMutex;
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

void saveStatusData(const std::string& directory, int chunk)
{
	using namespace std::chrono_literals;
	char statusName[256];
	snprintf(statusName, 256, "status%04d.json", chunk);
	std::filesystem::path lidarFilePath = std::filesystem::path(directory) / std::filesystem::path(statusName);
	std::cout << "Savig status to " << lidarFilePath << std::endl;
	std::ofstream lidarStream(lidarFilePath);
	lidarStream << produceReport(false);
	lidarStream.close();
	system("sync");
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
	int chunksInExperimentCS{0};
	int chunksInExperimentSS{0};

	int id_manifest = 0;
	if(stopScanDirectory.empty() && fileSystemClientPtr)
	{
		if(!fileSystemClientPtr->CreateDirectoryForStopScans(stopScanDirectory, id_manifest))
		{
			app_state = States::USB_IO_ERROR;
		}
	}
	if(stopScanDirectory.empty())
	{
		app_state = States::USB_IO_ERROR;
	}

	if(!fileSystemClientPtr->CreateDirectoryForContinousScanning(continousScanDirectory, id_manifest))
	{
		app_state = States::USB_IO_ERROR;
	}
	if(fileSystemClientPtr && device.operation.benchmarkUsb)
	{
		std::cout << "Benchmarking write speed" << std::endl;
		mandeye::usbWriteSpeed10Mb = fileSystemClientPtr->BenchmarkWriteSpeed("benchmark10.bin", 10);
		mandeye::usbWriteSpeed1Mb = fileSystemClientPtr->BenchmarkWriteSpeed("benchmark1.bin", 1);
		std::cout << "Benchmarking write speed done" << std::endl;
	}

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
				mandeye::gpioClientPtr->setLed(hardware::LED::LED_GPIO_STOP_SCAN, false);
				mandeye::gpioClientPtr->setLed(hardware::LED::LED_GPIO_COPY_DATA, false);
				mandeye::gpioClientPtr->setLed(hardware::LED::LED_GPIO_CONTINOUS_SCANNING, false);
				std::this_thread::sleep_for(1000ms);
				mandeye::gpioClientPtr->setLed(hardware::LED::LED_GPIO_STOP_SCAN, true);
				mandeye::gpioClientPtr->setLed(hardware::LED::LED_GPIO_COPY_DATA, false);
				mandeye::gpioClientPtr->setLed(hardware::LED::LED_GPIO_CONTINOUS_SCANNING, true);
				std::this_thread::sleep_for(1000ms);
				std::cout << "app_state == States::LIDAR_ERROR" << std::endl;
				if(!disableBuzzer)
				{
					mandeye::gpioClientPtr->beep({2000, 100, 2000, 100, 2000, 100, 10000});
				}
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
				mandeye::gpioClientPtr->setLed(hardware::LED::LED_GPIO_STOP_SCAN, false);
				mandeye::gpioClientPtr->setLed(hardware::LED::LED_GPIO_COPY_DATA, false);
				mandeye::gpioClientPtr->setLed(hardware::LED::LED_GPIO_CONTINOUS_SCANNING, false);
				std::this_thread::sleep_for(1000ms);
				mandeye::gpioClientPtr->setLed(hardware::LED::LED_GPIO_STOP_SCAN, false);
				mandeye::gpioClientPtr->setLed(hardware::LED::LED_GPIO_COPY_DATA, true);
				mandeye::gpioClientPtr->setLed(hardware::LED::LED_GPIO_CONTINOUS_SCANNING, false);
				std::this_thread::sleep_for(1000ms);
				std::cout << "app_state == States::USB_IO_ERROR" << std::endl;
				if(!disableBuzzer)
				{
					mandeye::gpioClientPtr->beep({2000, 100, 2000, 100, 2000, 100, 5000});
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
				isLidarError.store(true);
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
					isLidarError.store(true);
				}
			}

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
				app_state = States::LIDAR_ERROR;
			}
			if(gpioClientPtr)
			{
				mandeye::gpioClientPtr->setLed(hardware::LED::LED_GPIO_STOP_SCAN, false);
				mandeye::gpioClientPtr->setLed(hardware::LED::LED_GPIO_COPY_DATA, false);
				mandeye::gpioClientPtr->setLed(hardware::LED::LED_GPIO_CONTINOUS_SCANNING, false);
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

				auto [lidarBuffer, imuBuffer] = lidarClientPtr->retrieveData();
				std::deque<std::string> gnssBuffer;
				std::deque<std::string> gnssRawBuffer;

				if(gnssClientPtr)
				{
					gnssBuffer = gnssClientPtr->retrieveData();
					gnssRawBuffer = gnssClientPtr->retrieveRawData();
				}
				if(continousScanDirectory == "")
				{
					app_state = States::USB_IO_ERROR;
				}
				else
				{
					auto [fn, saveStats] = savePointcloudData(lidarBuffer,
															  continousScanDirectory,
															  chunksInExperimentCS + chunksInExperimentSS,
															  device.operation.beepOnLaz && !disableBuzzer);
					if(saveStats)
					{
						std::lock_guard<std::mutex> lock(lastSaveMutex);
						lastFileSaveStats = *saveStats;
					}
					saveImuData(imuBuffer, continousScanDirectory, chunksInExperimentCS + chunksInExperimentSS);
					saveStatusData(continousScanDirectory, chunksInExperimentCS + chunksInExperimentSS);
					auto lidarList = lidarClientPtr->getSerialNumberToLidarIdMapping();
					saveLidarList(lidarList, continousScanDirectory, chunksInExperimentCS + chunksInExperimentSS);
					if(gnssClientPtr)
					{
						saveGnssData(gnssBuffer, continousScanDirectory, chunksInExperimentCS + chunksInExperimentSS);
						saveGnssRawData(gnssRawBuffer, continousScanDirectory, chunksInExperimentCS + chunksInExperimentSS);
					}

					mandeye::gpioClientPtr->setLed(hardware::LED::LED_GPIO_COPY_DATA, false);
					chunksInExperimentCS++;
				}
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
		else if(app_state == States::STOPPING)
		{
			mandeye::gpioClientPtr->setLed(hardware::LED::LED_GPIO_CONTINOUS_SCANNING, true);
			mandeye::gpioClientPtr->setLed(hardware::LED::LED_GPIO_COPY_DATA, true);

			auto [lidarBuffer, imuBuffer] = lidarClientPtr->retrieveData();
			std::deque<std::string> gnssData;
			lidarClientPtr->stopLog();
			if(gnssClientPtr)
			{
				gnssData = gnssClientPtr->retrieveData();
				gnssClientPtr->stopLog();
			}

			for(int i = 0; i < 20; i++)
			{
				mandeye::gpioClientPtr->setLed(hardware::LED::LED_GPIO_CONTINOUS_SCANNING, true);
				std::this_thread::sleep_for(50ms);
				mandeye::gpioClientPtr->setLed(hardware::LED::LED_GPIO_CONTINOUS_SCANNING, false);
				std::this_thread::sleep_for(50ms);
			}

			mandeye::gpioClientPtr->setLed(hardware::LED::LED_GPIO_CONTINOUS_SCANNING, true);
			mandeye::gpioClientPtr->setLed(hardware::LED::LED_GPIO_COPY_DATA, true);

			if(continousScanDirectory.empty())
			{
				app_state = States::USB_IO_ERROR;
			}
			else
			{
				auto [fn, saveStats] = savePointcloudData(
					lidarBuffer, continousScanDirectory, chunksInExperimentCS + chunksInExperimentSS, device.operation.beepOnLaz && !disableBuzzer);
				if(saveStats)
				{
					std::lock_guard<std::mutex> lock(lastSaveMutex);
					lastFileSaveStats = *saveStats;
				}
				saveImuData(imuBuffer, continousScanDirectory, chunksInExperimentCS + chunksInExperimentSS);
				saveStatusData(continousScanDirectory, chunksInExperimentCS + chunksInExperimentSS);
				auto lidarList = lidarClientPtr->getSerialNumberToLidarIdMapping();
				saveLidarList(lidarList, continousScanDirectory, chunksInExperimentCS + chunksInExperimentSS);

				if(gnssClientPtr)
				{
					saveGnssData(gnssData, continousScanDirectory, chunksInExperimentCS + chunksInExperimentSS);
				}
				chunksInExperimentCS++;
				mandeye::gpioClientPtr->setLed(hardware::LED::LED_GPIO_COPY_DATA, false);
				app_state = States::IDLE;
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
		else if(app_state == States::STOPING_STOP_SCAN)
		{
			if(gpioClientPtr)
			{
				mandeye::gpioClientPtr->setLed(hardware::LED::LED_GPIO_COPY_DATA, true);
			}
			auto [lidarBuffer, imuBuffer] = lidarClientPtr->retrieveData();
			std::deque<std::string> gnssData;
			lidarClientPtr->stopLog();
			if(gnssClientPtr)
			{
				gnssData = gnssClientPtr->retrieveData();
				gnssClientPtr->stopLog();
			}
			if(stopScanDirectory.empty())
			{
				app_state = States::USB_IO_ERROR;
			}
			else
			{
				auto [fn, saveStats] = savePointcloudData(
					lidarBuffer, stopScanDirectory, chunksInExperimentCS + chunksInExperimentSS, device.operation.beepOnLaz && !disableBuzzer);
				if(saveStats)
				{
					std::lock_guard<std::mutex> lock(lastSaveMutex);
					lastFileSaveStats = *saveStats;
				}
				saveImuData(imuBuffer, stopScanDirectory, chunksInExperimentCS + chunksInExperimentSS);
				saveStatusData(stopScanDirectory, chunksInExperimentCS + chunksInExperimentSS);

				auto lidarList = lidarClientPtr->getSerialNumberToLidarIdMapping();
				saveLidarList(lidarList, stopScanDirectory, chunksInExperimentCS + chunksInExperimentSS);

				if(gnssClientPtr)
				{
					saveGnssData(gnssData, stopScanDirectory, chunksInExperimentCS + chunksInExperimentSS);
				}
				chunksInExperimentSS++;

				if(gpioClientPtr)
				{
					mandeye::gpioClientPtr->setLed(hardware::LED::LED_GPIO_COPY_DATA, false);
					mandeye::gpioClientPtr->setLed(hardware::LED::LED_GPIO_STOP_SCAN, false);
				}

				app_state = States::IDLE;
			}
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
	mandeye::disableBuzzer = utils::getEnvBool("MANDEYE_DISABLE_BUZZER", false);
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
		mandeye::isLidarError.store(true);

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
