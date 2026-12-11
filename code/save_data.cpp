#include "save_data.h"
#include <cerrno>
#include <chrono>
#include <dirent.h>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <system_error>
#include <unistd.h>

namespace mandeye
{
namespace
{
template <typename Write>
void writeFile(const std::filesystem::path& path, Write write)
{
	std::ofstream out(path);
	if(!out)
		throw std::runtime_error(path.string() + ": cannot open for writing");
	write(out);
	out.close();
	if(!out)
		throw std::runtime_error(path.string() + ": write or close failed");
}
} // namespace

LazStats saveScanData(const ScanChunk& data,
					  const std::filesystem::path& directory,
					  int chunk,
					  const std::function<std::string(const LazStats&)>& statusReport)
{
	auto closeDirectory = [](DIR* handle) { closedir(handle); };
	std::unique_ptr<DIR, decltype(closeDirectory)> dir(opendir(directory.c_str()), closeDirectory);
	if(!dir)
		throw std::system_error(errno, std::generic_category(), "opening scan directory " + directory.string());
	auto syncDirectory = [&]() {
		if(syncfs(dirfd(dir.get())) < 0)
			throw std::system_error(errno, std::generic_category(), "syncing scan directory " + directory.string());
	};
	std::ostringstream number;
	number << std::setfill('0') << std::setw(4) << chunk;
	auto file = [&](const char* prefix, const char* extension) { return directory / (prefix + number.str() + extension); };

	const auto start = std::chrono::steady_clock::now();
	const auto lidar = file("lidar", ".laz");
	auto stats = saveLaz(lidar.string(), data.points, data.stationary ? 1 : data.decimation);
	if(!stats)
		throw std::runtime_error(lidar.string() + ": could not write LAZ");
	syncDirectory();
	stats->m_saveDurationSec2 = std::chrono::duration<float>(std::chrono::steady_clock::now() - start).count();

	writeFile(file("imu", ".csv"), [&](std::ostream& out) {
		out << "timestamp gyroX gyroY gyroZ accX accY accZ imuId timestampUnix\n";
		for(const auto& p : *data.imu)
		{
			if(p.timestamp > 0)
				out << p.timestamp << " " << p.gyro_x << " " << p.gyro_y << " " << p.gyro_z << " " << p.acc_x << " " << p.acc_y << " " << p.acc_z
					<< " " << p.laser_id << " " << p.epoch_time << "\n";
		}
	});
	writeFile(file("lidar", ".sn"), [&](std::ostream& out) {
		for(const auto& [id, sn] : data.lidars)
			out << id << " " << sn << "\n";
	});
	auto writeGnss = [&](const auto& lines, const char* extension) {
		if(lines)
			writeFile(file("gnss", extension), [&](std::ostream& out) {
				for(const auto& line : *lines)
					out << line;
			});
	};
	writeGnss(data.gnss, ".gnss");
	writeGnss(data.gnssRaw, ".nmea");
	writeFile(file("status", ".json"), [&](std::ostream& out) { out << statusReport(*stats); });
	syncDirectory();
	return *stats;
}
} // namespace mandeye
