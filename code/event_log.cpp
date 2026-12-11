#include "event_log.h"

#include <chrono>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>

namespace mandeye
{
namespace
{
// Enough for a long session without the drive; older lines are dropped first.
constexpr size_t kMaxPending = 2000;
} // namespace

void EventLog::setTarget(const std::filesystem::path& file, std::function<bool()> canWrite)
{
	std::lock_guard<std::mutex> lock(m_mutex);
	m_file = file;
	m_canWrite = std::move(canWrite);
}

void EventLog::setPosition(const std::string& directory, int lazNumber)
{
	std::lock_guard<std::mutex> lock(m_mutex);
	m_directory = std::filesystem::path(directory).filename().string();
	m_lazNumber = lazNumber;
}

void EventLog::clearPosition()
{
	std::lock_guard<std::mutex> lock(m_mutex);
	m_directory.clear();
	m_lazNumber = -1;
}

void EventLog::add(const std::string& kind, const std::string& text)
{
	// The Raspberry has no clock of its own without a battery or network, so the time can be wrong;
	// the LAZ number is the reliable position.
	const std::time_t now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
	std::tm local{};
	localtime_r(&now, &local);
	std::ostringstream line;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		line << std::put_time(&local, "%Y-%m-%d %H:%M:%S") << "  " << (m_directory.empty() ? "-" : m_directory) << "  ";
		if(m_lazNumber >= 0)
			line << "LAZ " << std::setfill('0') << std::setw(4) << m_lazNumber;
		else
			line << "LAZ -";
		line << "  " << kind << "  " << text;
		m_pending.push_back(line.str());
		while(m_pending.size() > kMaxPending)
			m_pending.pop_front();
	}
	std::cout << "LOG: " << line.str() << std::endl;
	flush();
}

void EventLog::flush()
{
	std::lock_guard<std::mutex> lock(m_mutex);
	if(m_pending.empty() || m_file.empty() || (m_canWrite && !m_canWrite()))
		return;
	std::ofstream out(m_file, std::ios::app | std::ios::binary);
	if(!out)
		return;
	for(const auto& line : m_pending)
		out << line << "\r\n"; // Windows line ends, so the file reads well in Notepad too
	out.close();
	if(out)
		m_pending.clear();
}
} // namespace mandeye
