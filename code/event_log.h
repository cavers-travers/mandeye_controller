#pragma once
#include <deque>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>

namespace mandeye
{
//! LOG.txt on the recording drive: one line per problem, recording start and stop, or automatic change,
//! with the LAZ file it happened at. A scanner without a display tells its operator only by sound;
//! this file says what the sound was about.
//! While the drive is missing the lines wait in memory and are written once it is back.
class EventLog
{
public:
	static constexpr char kFileName[] = "LOG.txt";

	//! file: path of LOG.txt; canWrite: whether the drive is there (so nothing is written to the SD card)
	void setTarget(const std::filesystem::path& file, std::function<bool()> canWrite);

	//! The recording directory and the number of the LAZ file being recorded, written in each line.
	void setPosition(const std::string& directory, int lazNumber);
	//! Not recording: lines show "-" instead of a directory and LAZ number.
	void clearPosition();

	//! kind: START, STOP, ERROR, WARNING, CLEARED, AUTO, SETTINGS, LIDARS
	void add(const std::string& kind, const std::string& text);

	//! Writes waiting lines if the drive is there.
	void flush();

private:
	std::mutex m_mutex;
	std::filesystem::path m_file;
	std::function<bool()> m_canWrite;
	std::string m_directory;
	int m_lazNumber{-1};
	std::deque<std::string> m_pending;
};
} // namespace mandeye
