#include "settings.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <unistd.h>

namespace mandeye
{
bool Settings::operator==(const Settings& other) const
{
	return fileLengthS == other.fileLengthS && stopScanS == other.stopScanS && decimation == other.decimation &&
		   cameraInstalled == other.cameraInstalled && cameraIntervalMs == other.cameraIntervalMs && lidarCount == other.lidarCount;
}

namespace settings
{
namespace
{
enum class Key
{
	FileLength,
	StopScan,
	Decimation,
	CameraInstalled,
	CameraInterval,
	LidarCount,
};

// Spellings accepted in the file; the first of each key is the one written when a line is missing.
const std::vector<std::pair<std::string, Key>> kKeyNames{
	{"FILE LENGTH", Key::FileLength},
	{"STOP SCAN TIME", Key::StopScan},
	{"STOP SCAN", Key::StopScan},
	{"DECIMATION", Key::Decimation},
	{"CAMERA INSTALLED", Key::CameraInstalled},
	{"CAMERA INTERVAL", Key::CameraInterval},
	{"CAM. INTERVAL", Key::CameraInterval},
	{"CAM INTERVAL", Key::CameraInterval},
	{"LIDAR COUNT", Key::LidarCount},
	{"LIDAR COUNTS", Key::LidarCount},
};

const std::map<Key, std::string> kWrittenKey{
	{Key::FileLength, "FILE LENGTH [s]"},
	{Key::StopScan, "STOP SCAN TIME [s]"},
	{Key::Decimation, "DECIMATION"},
	{Key::CameraInstalled, "CAMERA INSTALLED"},
	{Key::CameraInterval, "CAMERA INTERVAL [s]"},
	{Key::LidarCount, "LIDAR COUNT"},
};

std::string trim(const std::string& text)
{
	const auto first = text.find_first_not_of(" \t\r\n");
	if(first == std::string::npos)
		return "";
	const auto last = text.find_last_not_of(" \t\r\n");
	return text.substr(first, last - first + 1);
}

// "File length [s]" -> "FILE LENGTH"
std::string normalizeKey(const std::string& raw)
{
	std::string key;
	bool inUnit = false;
	bool space = false;
	for(const unsigned char c : raw)
	{
		if(c == '[')
			inUnit = true;
		else if(c == ']')
			inUnit = false;
		else if(!inUnit)
		{
			if(std::isspace(c))
				space = !key.empty();
			else
			{
				if(space)
					key += ' ';
				space = false;
				key += static_cast<char>(std::toupper(c));
			}
		}
	}
	return key;
}

// Splits "KEY [unit]: value" into the key as written and the value; false for comments and other lines.
bool splitLine(const std::string& line, std::string& keyPart, std::string& value, Key& key)
{
	const std::string text = trim(line);
	if(text.empty() || text[0] == '#')
		return false;
	const auto colon = text.find_first_of(":=");
	if(colon == std::string::npos)
		return false;
	const std::string name = normalizeKey(text.substr(0, colon));
	const auto it = std::find_if(kKeyNames.begin(), kKeyNames.end(), [&](const auto& entry) { return entry.first == name; });
	if(it == kKeyNames.end())
		return false;
	keyPart = trim(text.substr(0, colon));
	value = trim(text.substr(colon + 1));
	key = it->second;
	return true;
}

// "0,5 s" -> 0.5; a decimal comma is accepted, as phones in many countries type it.
bool parseNumber(std::string text, double& number)
{
	std::replace(text.begin(), text.end(), ',', '.');
	text = trim(text);
	if(!text.empty() && (text.back() == 's' || text.back() == 'S'))
		text = trim(text.substr(0, text.size() - 1));
	if(text.empty())
		return false;
	char* end = nullptr;
	number = std::strtod(text.c_str(), &end);
	return end && *end == '\0' && std::isfinite(number);
}

bool allowed(const std::vector<int>& values, int value)
{
	return std::find(values.begin(), values.end(), value) != values.end();
}

std::string valueText(const Settings& s, Key key)
{
	switch(key)
	{
	case Key::FileLength:
		return std::to_string(s.fileLengthS);
	case Key::StopScan:
		return std::to_string(s.stopScanS);
	case Key::Decimation:
		return std::to_string(s.decimation);
	case Key::CameraInstalled:
		return std::to_string(s.cameraInstalled);
	case Key::CameraInterval: {
		std::string text = secondsText(s.cameraIntervalMs);
		return text.substr(0, text.size() - 1); // without the "s", the unit is in the key
	}
	case Key::LidarCount:
		return std::to_string(s.lidarCount);
	}
	return "";
}

std::string defaultText(const Settings& s)
{
	std::ostringstream t;
	t << "FILE LENGTH [s]: " << valueText(s, Key::FileLength) << "\n"
	  << "# available values: 1; 2; 5; 10; 20; 50;\n"
	  << "# default value: 10\n"
	  << "# This number informs Mandeye about the time\n"
	  << "# interval that subsequent data files should cover.\n"
	  << "# Their duration can affect further processing,\n"
	  << "# especially when issues arise regarding geometric correction.\n"
	  << "\n"
	  << "STOP SCAN TIME [s]: " << valueText(s, Key::StopScan) << "\n"
	  << "# available values: 10; 20; 30; 50;\n"
	  << "# default value: 30\n"
	  << "# The same situation as above.\n"
	  << "# Longer files yield better results\n"
	  << "# when calibrating Mandeye with two lidars.\n"
	  << "\n"
	  << "DECIMATION: " << valueText(s, Key::Decimation) << "\n"
	  << "# available values: 1; 2; 4; 6; 8; 10;\n"
	  << "# default value: 1\n"
	  << "# Decimation allows for a reduction\n"
	  << "# in the amount of data saved (limiting file size).\n"
	  << "# A value of 1 means all lidar data will be saved;\n"
	  << "# a value of 10 means only every tenth point will be saved.\n"
	  << "# Stop scans are never decimated.\n"
	  << "\n"
	  << "CAMERA INSTALLED: " << valueText(s, Key::CameraInstalled) << "\n"
	  << "# available values: 0; 1;\n"
	  << "# default value: 0\n"
	  << "# It tells Mandeye whether a camera is installed.\n"
	  << "# If the value is 1 and no camera is detected, you will receive a warning.\n"
	  << "# If the value is 0 and a camera is detected, it is changed to 1 automatically.\n"
	  << "\n"
	  << "CAMERA INTERVAL [s]: " << valueText(s, Key::CameraInterval) << "\n"
	  << "# available values: 0.2; 0.3; 0.5; 1; 1.5; 2; 5; 10;\n"
	  << "# default value: 0.5\n"
	  << "\n"
	  << "LIDAR COUNT: " << valueText(s, Key::LidarCount) << "\n"
	  << "# available values: 1; 2;\n"
	  << "# default value: 1\n"
	  << "# This information tells Mandeye\n"
	  << "# how many lidars are connected.\n"
	  << "# If more lidars are detected, this value is corrected automatically.\n"
	  << "# If fewer are detected, you will be notified.\n";
	return t.str();
}

// Writes the whole file and flushes it to the drive, so pulling the drive right after a save keeps it.
bool writeFileSynced(const std::filesystem::path& file, const std::string& text, std::string& error)
{
	const auto temporary = std::filesystem::path(file.string() + ".tmp");
	FILE* out = std::fopen(temporary.c_str(), "wb");
	if(!out)
	{
		error = temporary.string() + ": cannot open for writing";
		return false;
	}
	const bool written = std::fwrite(text.data(), 1, text.size(), out) == text.size() && std::fflush(out) == 0 && fsync(fileno(out)) == 0;
	const bool closed = std::fclose(out) == 0;
	std::error_code ec;
	if(!written || !closed)
	{
		std::filesystem::remove(temporary, ec);
		error = temporary.string() + ": write failed";
		return false;
	}
	std::filesystem::rename(temporary, file, ec);
	if(ec)
	{
		std::filesystem::remove(temporary, ec);
		error = file.string() + ": " + ec.message();
		return false;
	}
	return true;
}

std::string withLineEnds(const std::string& text, bool crlf)
{
	if(!crlf)
		return text;
	std::string out;
	out.reserve(text.size() + text.size() / 20);
	for(const char c : text)
	{
		if(c == '\n')
			out += '\r';
		out += c;
	}
	return out;
}
} // namespace

LoadResult load(const std::filesystem::path& file)
{
	LoadResult result;
	Settings& s = result.settings;
	std::ifstream in(file, std::ios::binary);
	if(!in)
	{
		std::error_code ec;
		if(std::filesystem::exists(file, ec))
		{
			result.problems.push_back("CANNOT READ");
			return result;
		}
		std::string error;
		// Windows line ends, so the file reads well in Notepad too.
		if(writeFileSynced(file, withLineEnds(defaultText(s), true), error))
			result.created = true;
		else
			std::cerr << "Settings: " << error << std::endl;
		return result;
	}

	std::map<Key, bool> seen;
	std::string line;
	bool firstLine = true;
	while(std::getline(in, line))
	{
		if(firstLine && line.rfind("\xEF\xBB\xBF", 0) == 0) // byte order mark some editors add
			line = line.substr(3);
		firstLine = false;
		std::string keyPart, value;
		Key key;
		if(!splitLine(line, keyPart, value, key))
			continue;
		seen[key] = true;
		double number = 0;
		const bool isNumber = parseNumber(value, number);
		const int whole = static_cast<int>(std::lround(number));
		const bool isWhole = isNumber && std::fabs(number - whole) < 1e-6;
		switch(key)
		{
		case Key::FileLength:
			if(isWhole && allowed(kFileLengthsS, whole))
				s.fileLengthS = whole;
			else
				result.problems.push_back("FILE LENGTH");
			break;
		case Key::StopScan:
			if(isWhole && allowed(kStopScansS, whole))
				s.stopScanS = whole;
			else
				result.problems.push_back("STOP SCAN TIME");
			break;
		case Key::Decimation:
			if(isWhole && allowed(kDecimations, whole))
				s.decimation = whole;
			else
				result.problems.push_back("DECIMATION");
			break;
		case Key::CameraInstalled:
			if(isWhole && allowed(kCameraInstalled, whole))
				s.cameraInstalled = whole;
			else
				result.problems.push_back("CAMERA INSTALLED");
			break;
		case Key::CameraInterval: {
			const int ms = isNumber ? static_cast<int>(std::lround(number * 1000)) : -1;
			if(allowed(kCameraIntervalsMs, ms))
				s.cameraIntervalMs = ms;
			else
				result.problems.push_back("CAMERA INTERVAL");
			break;
		}
		case Key::LidarCount:
			if(isWhole && allowed(kLidarCounts, whole))
				s.lidarCount = whole;
			else
				result.problems.push_back("LIDAR COUNT");
			break;
		}
	}
	for(const auto& [key, name] : kWrittenKey)
		if(!seen[key])
			std::cerr << "Settings: " << name << " missing in " << file << ", using the default" << std::endl;
	for(const auto& problem : result.problems)
		std::cerr << "Settings: " << problem << " in " << file << " is not an allowed value, using the default" << std::endl;
	return result;
}

bool save(const std::filesystem::path& file, const Settings& s, std::string& error)
{
	std::ifstream in(file, std::ios::binary);
	if(!in)
		return writeFileSynced(file, withLineEnds(defaultText(s), true), error);

	std::ostringstream out;
	std::map<Key, bool> written;
	std::string line;
	bool crlf = false;
	while(std::getline(in, line))
	{
		if(!line.empty() && line.back() == '\r')
		{
			crlf = true;
			line.pop_back();
		}
		std::string keyPart, value;
		Key key;
		if(splitLine(line, keyPart, value, key) && !written[key])
		{
			out << keyPart << ": " << valueText(s, key) << "\n";
			written[key] = true;
		}
		else
		{
			out << line << "\n";
		}
	}
	for(const auto& [key, name] : kWrittenKey)
		if(!written[key])
			out << "\n" << name << ": " << valueText(s, key) << "\n";
	in.close();
	return writeFileSynced(file, withLineEnds(out.str(), crlf), error);
}

std::string secondsText(int milliseconds)
{
	std::ostringstream t;
	if(milliseconds % 1000 == 0)
		t << milliseconds / 1000;
	else
		t << milliseconds / 1000 << '.' << (milliseconds % 1000) / 100;
	t << 's';
	return t.str();
}

std::string summary(const Settings& s)
{
	std::string camera = secondsText(s.cameraIntervalMs);
	camera.pop_back();
	camera = s.cameraInstalled ? "CAM" + camera : "NOCAM";
	return std::to_string(s.fileLengthS) + "s DEC" + std::to_string(s.decimation) + " " + camera + " L" + std::to_string(s.lidarCount);
}

int nextValue(const std::vector<int>& values, int current)
{
	const auto it = std::find(values.begin(), values.end(), current);
	if(it == values.end() || std::next(it) == values.end())
		return values.front();
	return *std::next(it);
}

int stepUp(const std::vector<int>& values, int current, int steps)
{
	auto it = std::find(values.begin(), values.end(), current);
	if(it == values.end())
		return current;
	const auto index = std::min<size_t>(static_cast<size_t>(it - values.begin()) + static_cast<size_t>(std::max(0, steps)), values.size() - 1);
	return values[index];
}
} // namespace settings
} // namespace mandeye
