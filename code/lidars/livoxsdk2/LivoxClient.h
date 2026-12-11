#pragma once

#include "lidars/BaseLidarClient.h"
#include "livox_lidar_def.h"
#include "utils/TimeStampProvider.h"
#include <array>
#include <atomic>
#include <chrono>
#include <deque>
#include <mutex>
#include <nlohmann/json.hpp>
#include <optional>
#include <set>
#include <thread>
namespace mandeye
{

class LivoxClient : public BaseLidarClient
{
public:
	nlohmann::json produceStatus() override;

	//! starts LivoxSDK2, interface is IP of listen interface (IP of network cards with Livox connected
	bool startListener(const std::string& interfaceIp) override;

	//! Start log to memory data from Lidar and IMU
	void startLog() override;

	//! Stops log to memory data from Lidar and IMU
	void stopLog() override;

	std::pair<LidarPointsBufferPtr, LidarIMUBufferPtr> retrieveData() override;

	//! Return current mapping from serial number to lidar id
	std::unordered_map<uint32_t, std::string> getSerialNumberToLidarIdMapping() const override;

	//! Returns if Lidar is synced (PPS or PTP)
	bool isSynced() override;

	//! Returns true if a point cloud packet arrived within the last kDataFlowTimeout
	bool isDataFlowing() const override;

	//! Point cloud packets received since start, per lidar id
	std::map<uint16_t, uint64_t> getPacketCounters() const override;

	//! Lidar health codes (HMS) that the operator should act on, e.g. "LIDAR 1 DIRTY"
	std::vector<std::string> getHealthWarnings() const override;

	//! Largest difference between the clocks of the lidars that sent data in the last second
	std::optional<double> getClockSpread() const override;

	std::optional<int> detectedLidarCount() const override;

	// mandeye_utils::TimeStampProvider overrides ...
	double getTimestamp() override;
	double getSessionDuration() override;
	double getSessionStart() override;
	void initializeDuration() override;
	// periodically ask lidars for status
	void testThread();

private:
	bool isDone{false};
	std::thread m_livoxWatchThread;
	std::mutex m_bufferImuMutex;
	mutable std::mutex m_bufferLidarMutex;

	LidarPointsBufferPtr m_bufferLivoxPtr{nullptr};
	LidarIMUBufferPtr m_bufferIMUPtr{nullptr};

	std::mutex m_timestampMutex;
	uint64_t m_timestamp{0};
	uint64_t m_elapsed{0};

	//! steady_clock time (ns since its epoch) of the last point cloud packet, 0 if none yet
	std::atomic<int64_t> m_lastPointPacketSteadyNs{0};
	static constexpr std::chrono::seconds kDataFlowTimeout{2};
	std::optional<uint64_t> m_sessionStart;

	//! Point cloud packets per lidar id; counted in the SDK callback without a lock
	static constexpr size_t kMaxLidars = 8;
	std::array<std::atomic<uint64_t>, kMaxLidars> m_packetsPerLidar{};

	static void saveTimeStamp(LivoxClient* client, uint64_t timestamp);
	//! Multilovx support
	mutable std::mutex m_lidarInfoMutex;
	std::unordered_map<uint32_t, uint64_t> m_recivedImuMsgs;
	std::unordered_map<uint32_t, uint64_t> m_recivedPointMessages;
	std::unordered_map<uint32_t, LivoxLidarInfo> m_LivoxLidarInfo;
	std::unordered_map<uint32_t, int32_t> m_LivoxLidarWorkMode;
	std::unordered_map<uint32_t, int32_t> m_LivoxLidarTimeSync;
	//! Latest HMS codes per handle (key 0x8011, 8 codes, 0 = none), from the periodic internal info query
	std::unordered_map<uint32_t, std::array<uint32_t, 8>> m_hmsCodes;

	std::unordered_map<uint32_t, uint64_t> m_handleToLastTimestamp;
	//! Per handle: lidar time minus steady_clock time at the last packet, and that steady_clock time (ns).
	//! Guarded by m_bufferLidarMutex.
	std::unordered_map<uint32_t, std::pair<int64_t, int64_t>> m_handleToClockOffset;
	std::unordered_map<uint32_t, std::string> m_handleToSerialNumber;
	double m_time_diff;
	//! This is a set of serial numbers that we have already seen, its used to find lidarId
	std::set<std::string> m_serialNumbers;

	bool init_succes{false};

	//! converts a handle to a lidar id. The logic is as follows:
	//! id is zero for lidar with smallest Serial number
	//! @param handle the handle to convert
	uint16_t handleToLidarId(uint32_t handle) const;

	static constexpr char config[] =
		R"(
{
	"MID360s": {
		"lidar_net_info" : {
			"cmd_data_port": 56100,
			"push_msg_port": 56200,
			"point_data_port": 56300,
			"imu_data_port": 56400,
			"log_data_port": 56500
		},
		"host_net_info" : {
			"cmd_data_ip" : "${HOSTIP}",
			"cmd_data_port": 56101,
			"push_msg_ip": "${HOSTIP}",
			"push_msg_port": 56201,
			"point_data_ip": "${HOSTIP}",
			"point_data_port": 56301,
			"imu_data_ip" : "${HOSTIP}",
			"imu_data_port": 56401,
			"log_data_ip" : "${HOSTIP}",
			"log_data_port": 56501
		}
	},
	"MID360": {
		"lidar_net_info" : {
			"cmd_data_port": 56100,
			"push_msg_port": 56200,
			"point_data_port": 56300,
			"imu_data_port": 56400,
			"log_data_port": 56500
		},
		"host_net_info" : {
			"cmd_data_ip" : "${HOSTIP}",
			"cmd_data_port": 56101,
			"push_msg_ip": "${HOSTIP}",
			"push_msg_port": 56201,
			"point_data_ip": "${HOSTIP}",
			"point_data_port": 56301,
			"imu_data_ip" : "${HOSTIP}",
			"imu_data_port": 56401,
			"log_data_ip" : "${HOSTIP}",
			"log_data_port": 56501
		}
	},
	"HAP": {
		"lidar_net_info" : {
			"cmd_data_port": 56000,
			"push_msg_port": 0,
			"point_data_port": 57000,
			"imu_data_port": 58000,
			"log_data_port": 59000
		},
		"host_net_info" : {
			"cmd_data_ip" : "${HOSTIP}",
			"cmd_data_port": 56000,
			"push_msg_ip": "",
			"push_msg_port": 0,
			"point_data_ip": "${HOSTIP}",
			"point_data_port": 57000,
			"imu_data_ip" : "${HOSTIP}",
			"imu_data_port": 58000,
			"log_data_ip" : "",
			"log_data_port": 59000
		}
	}
}

)";

	// callbacks
	static void PointCloudCallback(uint32_t handle, const uint8_t dev_type, LivoxLidarEthernetPacket* data, void* client_data);

	static void ImuDataCallback(uint32_t handle, const uint8_t dev_type, LivoxLidarEthernetPacket* data, void* client_data);

	static void WorkModeCallback(livox_status status, uint32_t handle, LivoxLidarAsyncControlResponse* response, void* client_data);

	static void SetIpInfoCallback(livox_status status, uint32_t handle, LivoxLidarAsyncControlResponse* response, void* client_data);

	static void RebootCallback(livox_status status, uint32_t handle, LivoxLidarRebootResponse* response, void* client_data);

	static void QueryInternalInfoCallback(livox_status status, uint32_t handle, LivoxLidarDiagInternalInfoResponse* packet, void* client_data);

	static void LidarInfoChangeCallback(const uint32_t handle, const LivoxLidarInfo* info, void* client_data);
};

} // namespace mandeye
extern "C" void* create_livox_client()
{
	return new mandeye::LivoxClient();
}

extern "C" void destroy_livox_client(void* ptr)
{
	delete static_cast<mandeye::LivoxClient*>(ptr);
}
