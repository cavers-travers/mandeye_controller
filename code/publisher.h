#pragma once
#include "utils/TimeStampReceiver.h"
#include <atomic>
#include <mutex>
#include <nlohmann/json.hpp>
#include <string>
#include <thread>
#include <vector>
#include <zmq.hpp>
namespace mandeye
{
class Publisher : public mandeye_utils::TimeStampReceiver
{
public:
	std::string_view ContinuesMode = "ContinuesMode";
	std::string_view StopScanMode = "ChunkedMode";
	explicit Publisher(std::shared_ptr<mandeye_utils::TimeStampProvider> provider);
	~Publisher();
	Publisher(const Publisher&) = delete;
	Publisher& operator=(const Publisher&) = delete;
	void publish(const nlohmann::json& data);
	void SetWorkingDirectory(const std::string& stopScanDirectory, const std::string& continousScanDirectory);
	void SetMode(const std::string& mode);
	//! Decimation step and point count of the last saved LAZ (shown on the OLED).
	void SetLastLaz(int decimationStep, uint64_t pointsCount);
	//! Short reason of LIDAR_ERROR or USB_IO_ERROR; empty when there is no error.
	void SetErrorReason(const std::string& reason);
	//! Reason of a second error waiting behind the shown one; empty when there is none.
	void SetNextErrorReason(const std::string& reason);
	//! Problems that do not stop recording, e.g. "LIDAR 1 DIRTY".
	void SetWarnings(const std::vector<std::string>& warnings);
	//! Free space the controller keeps on the drive; recording stops below it.
	void SetMinFreeMb(float minFreeMb);
	//! Lines the OLED shows instead of its status (settings menu, lidar count question); empty for the status.
	void SetScreen(const std::vector<std::string>& lines);
	//! Settings summary for the OLED, and whether pressing both buttons opens the settings menu.
	void SetSettingsInfo(const std::string& summary, bool menuAvailable);
	//! Time between photos the cameras should use now.
	void SetCameraIntervalMs(int intervalMs);

private:
	void worker();
	std::atomic<bool> m_running{true};
	std::string m_continousScanDirectory;
	std::string m_stopScanDirectory;
	std::string m_mode;
	int m_lastDecimationStep{0}; // 0 until the first LAZ is saved
	uint64_t m_lastPointsCount{0};
	std::string m_errorReason;
	std::string m_nextErrorReason;
	std::vector<std::string> m_warnings;
	float m_minFreeMb{0};
	std::vector<std::string> m_screen;
	std::string m_settingsSummary;
	bool m_menuAvailable{false};
	int m_cameraIntervalMs{0}; // 0 until the settings are known
	zmq::context_t m_context;
	zmq::socket_t m_publisher;
	std::thread m_thread;
	std::mutex m_mutex;
	double m_lastTime = 0;
};
} // namespace mandeye