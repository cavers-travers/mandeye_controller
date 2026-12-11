#include "publisher.h"

namespace mandeye
{
Publisher::Publisher(std::shared_ptr<mandeye_utils::TimeStampProvider> provider)
	: m_context(1)
	, m_publisher(m_context, ZMQ_PUB)
{
	m_publisher.bind("tcp://*:5556");
	m_publisher.setsockopt(ZMQ_CONFLATE, 1); // Keep only the latest task
	SetTimeStampProvider(std::move(provider));
	m_thread = std::thread(&Publisher::worker, this);
}
Publisher::~Publisher()
{
	m_running = false;
	m_thread.join();
	m_publisher.close();
}

void Publisher::publish(const nlohmann::json& data)
{
	auto dataMessage = data.dump();
	zmq::message_t message(dataMessage.c_str(), dataMessage.size());
	m_publisher.send(message, zmq::send_flags::none);
}

void Publisher::worker()
{
	while(m_running)
	{
		std::this_thread::sleep_for(std::chrono::milliseconds(25));
		const double time = GetTimeStamp();
		const double elapsed = GetSessionDuration();
		nlohmann::json data;
		if(std::floor(time) != std::floor(m_lastTime))
		{
			// longer report
			std::unique_lock<std::mutex> lock(m_mutex);
			data["time"] = static_cast<uint64_t>(time * 1e9);
			data["dur"] = static_cast<uint64_t>(elapsed * 1e9);
			data["stopScanDirectory"] = m_stopScanDirectory;
			data["continousScanDirectory"] = m_continousScanDirectory;
			data["mode"] = m_mode;
			data["decimation"] = m_lastDecimationStep;
			data["points"] = m_lastPointsCount;
			data["errorReason"] = m_errorReason;
			data["nextErrorReason"] = m_nextErrorReason;
			data["warnings"] = m_warnings;
			data["minFreeMb"] = m_minFreeMb;
			data["screen"] = m_screen;
			data["settings"] = m_settingsSummary;
			data["settingsMenu"] = m_menuAvailable;
			if(m_cameraIntervalMs > 0)
				data["cameraIntervalMs"] = m_cameraIntervalMs;
			m_lastTime = time;
		}
		else
		{
			// short report
			std::unique_lock<std::mutex> lock(m_mutex);
			data["time"] = static_cast<uint64_t>(time * 1e9);
			data["dur"] = static_cast<uint64_t>(elapsed * 1e9);
			// The menu follows the buttons, so it goes out with every report.
			data["screen"] = m_screen;
		}
		publish(data);
		std::this_thread::sleep_for(std::chrono::milliseconds(100));
	}
}

void Publisher::SetWorkingDirectory(const std::string& stopScanDirectory, const std::string& continousScanDirectory)
{
	std::unique_lock<std::mutex> lock(m_mutex);
	m_stopScanDirectory = stopScanDirectory;
	m_continousScanDirectory = continousScanDirectory;
}
void Publisher::SetMode(const std::string& mode)
{
	std::unique_lock<std::mutex> lock(m_mutex);
	m_mode = mode;
}
void Publisher::SetLastLaz(int decimationStep, uint64_t pointsCount)
{
	std::unique_lock<std::mutex> lock(m_mutex);
	m_lastDecimationStep = decimationStep;
	m_lastPointsCount = pointsCount;
}
void Publisher::SetErrorReason(const std::string& reason)
{
	std::unique_lock<std::mutex> lock(m_mutex);
	m_errorReason = reason;
}
void Publisher::SetNextErrorReason(const std::string& reason)
{
	std::unique_lock<std::mutex> lock(m_mutex);
	m_nextErrorReason = reason;
}
void Publisher::SetWarnings(const std::vector<std::string>& warnings)
{
	std::unique_lock<std::mutex> lock(m_mutex);
	m_warnings = warnings;
}
void Publisher::SetMinFreeMb(float minFreeMb)
{
	std::unique_lock<std::mutex> lock(m_mutex);
	m_minFreeMb = minFreeMb;
}
void Publisher::SetScreen(const std::vector<std::string>& lines)
{
	std::unique_lock<std::mutex> lock(m_mutex);
	m_screen = lines;
}
void Publisher::SetSettingsInfo(const std::string& summary, bool menuAvailable)
{
	std::unique_lock<std::mutex> lock(m_mutex);
	m_settingsSummary = summary;
	m_menuAvailable = menuAvailable;
}
void Publisher::SetCameraIntervalMs(int intervalMs)
{
	std::unique_lock<std::mutex> lock(m_mutex);
	m_cameraIntervalMs = intervalMs;
}

} // namespace mandeye
