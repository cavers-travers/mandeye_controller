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
	//! Problems that do not stop recording, e.g. "LIDAR 1 DIRTY".
	void SetWarnings(const std::vector<std::string>& warnings);
	//! Free space the controller keeps on the drive; recording stops below it.
	void SetMinFreeMb(float minFreeMb);

private:
	void worker();
	std::atomic<bool> m_running{true};
	std::string m_continousScanDirectory;
	std::string m_stopScanDirectory;
	std::string m_mode;
	int m_lastDecimationStep{0}; // 0 until the first LAZ is saved
	uint64_t m_lastPointsCount{0};
	std::string m_errorReason;
	std::vector<std::string> m_warnings;
	float m_minFreeMb{0};
	zmq::context_t m_context;
	zmq::socket_t m_publisher;
	std::thread m_thread;
	std::mutex m_mutex;
	double m_lastTime = 0;
};
} // namespace mandeye