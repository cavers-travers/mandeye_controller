#include "LivoxClient.h"
#include "fstream"
#include "livox_lidar_api.h"
#include "livox_lidar_def.h"
#include <algorithm>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <thread>

namespace mandeye
{

const std::unordered_map<int32_t, const char*> WorkModeToStr{
	{LivoxLidarWorkMode::kLivoxLidarNormal, "kLivoxLidarNormal"},
	{LivoxLidarWorkMode::kLivoxLidarWakeUp, "kLivoxLidarWakeUp"},
	{LivoxLidarWorkMode::kLivoxLidarSleep, "kLivoxLidarSleep"},
	{LivoxLidarWorkMode::kLivoxLidarError, "kLivoxLidarError"},
	{LivoxLidarWorkMode::kLivoxLidarPowerOnSelfTest, "kLivoxLidarPowerOnSelfTest"},
	{LivoxLidarWorkMode::kLivoxLidarMotorStarting, "kLivoxLidarMotorStarting"},
	{LivoxLidarWorkMode::kLivoxLidarMotorStoping, "kLivoxLidarMotorStoping"},
	{LivoxLidarWorkMode::kLivoxLidarUpgrade, "kLivoxLidarUpgrade"},
	{-1, "FailedToGetWorkMode"},

};

//! Short text for a Livox HMS abnormal ID, or empty for codes that are only kept in the status report.
//! Codes: https://livox-wiki-en.readthedocs.io/en/latest/tutorials/new_product/mid360/hms_code_mid360.html
std::string hmsText(uint16_t abnormalId, uint8_t level)
{
	switch(abnormalId)
	{
	case 0x0104: // window dirty, point cloud less reliable
		return "DIRTY";
	case 0x0102: // environment temperature slightly high
	case 0x0103: // environment temperature relatively high
	case 0x0111: // internal component temperature
	case 0x0112:
	case 0x0114: // environment temperature high
	case 0x0115: // environment temperature beyond the limit, lidar stopped
		return "HOT";
	case 0x0201: // scan module heating up after power-on: normal
		return "";
	default:
		break;
	}
	if(level >= 3) // error or fatal
	{
		std::ostringstream s;
		s << "FAULT " << std::hex << std::uppercase << std::setw(4) << std::setfill('0') << abnormalId;
		return s.str();
	}
	return ""; // other warnings (time sync, upgrade, ...) only go to the status report
}

std::string ReplaceAll(std::string str, const std::string& from, const std::string& to)
{
	size_t start_pos = 0;
	while((start_pos = str.find(from, start_pos)) != std::string::npos)
	{
		str.replace(start_pos, from.length(), to);
		start_pos += to.length(); // Handles case where 'to' is a substring of 'from'
	}
	return str;
}

nlohmann::json LivoxClient::produceStatus()
{
	nlohmann::json data;
	data["init_success"] = init_succes;
	data["is_synced"] = isSynced();
	data["data_flowing"] = isDataFlowing();
	if(!m_LivoxLidarInfo.empty())
	{
		data["LivoxLidarInfo"]["dev_type"] = m_LivoxLidarInfo.begin()->second.dev_type;
		data["LivoxLidarInfo"]["lidar_ip"] = m_LivoxLidarInfo.begin()->second.lidar_ip;
		data["LivoxLidarInfo"]["sn"] = m_LivoxLidarInfo.begin()->second.sn;

		auto array = nlohmann::json::array();
		for(auto& it : m_LivoxLidarInfo)
		{
			nlohmann::json livoxData;
			livoxData["dev_type"] = it.second.dev_type;
			livoxData["lidar_ip"] = it.second.lidar_ip;
			livoxData["sn"] = it.second.sn;
			array.push_back(livoxData);
		}
		data["multi"]["LivoxLidarInfo"] = array;
	}
	else
	{
		data["LivoxLidarInfo"]["dev_type"] = "null";
		data["LivoxLidarInfo"]["lidar_ip"] = "null";
		data["LivoxLidarInfo"]["sn"] = "null";
	}
	if(!m_recivedImuMsgs.empty())
	{
		data["counters"]["imu"] = m_recivedImuMsgs.begin()->second;
		auto array = nlohmann::json::array();
		for(auto& it : m_recivedImuMsgs)
		{
			array.push_back(it.second);
		}
		data["multi"]["imu"] = array;
	}
	else
	{
		data["counters"]["imu"] = 0;
	}
	if(!m_recivedPointMessages.empty())
	{
		data["counters"]["lidar"] = m_recivedPointMessages.begin()->second;
		auto array = nlohmann::json::array();
		for(auto& it : m_recivedPointMessages)
		{
			array.push_back(it.second);
		}
		data["multi"]["lidar"] = array;
	}
	else
	{
		data["counters"]["lidar"] = 0;
	}

	std::lock_guard<std::mutex> lcK1(m_bufferLidarMutex);
	std::lock_guard<std::mutex> lcK2(m_bufferImuMutex);
	data["LivoxLidarInfo"]["timestamp"] = m_timestamp;
	data["LivoxLidarInfo"]["timestamp_s"] = double(m_timestamp) / 1e9;
	data["LivoxLidarInfo"]["m_sessionStart"] = m_sessionStart.value_or(-1.f);
	data["LivoxLidarInfo"]["m_sessionStart_s"] = double(m_sessionStart.value_or(-1.f)) / 1e9;
	data["LivoxLidarInfo"]["m_elapsed"] = m_elapsed;
	data["LivoxLidarInfo"]["m_elapsed_s"] = double(m_elapsed) / 1e9;
	data["LivoxLidarInfo"]["m_time_diff"] = m_time_diff;
	auto arrayworkMode = nlohmann::json::array();
	for(auto& mode : m_LivoxLidarWorkMode)
	{
		std::string modeName;
		if(auto it = WorkModeToStr.find(mode.second); it != WorkModeToStr.end())
		{
			modeName = it->second;
		}
		else
		{
			modeName = "unknown";
		}
		std::stringstream oss;
		oss << mode.second << " " << modeName;
		arrayworkMode.push_back(oss.str());
	}
	data["multi"]["workmode"] = arrayworkMode;

	auto arrayTimeSync = nlohmann::json::array();
	for(auto& [_, mode] : m_LivoxLidarTimeSync)
	{
		arrayTimeSync.push_back(mode);
	}
	data["multi"]["timesyncmode"] = arrayTimeSync;

	{
		std::lock_guard<std::mutex> lcK(m_lidarInfoMutex);
		auto arrayHms = nlohmann::json::array();
		for(const auto& [handle, codes] : m_hmsCodes)
		{
			nlohmann::json lidar;
			lidar["lidar"] = handleToLidarId(handle);
			lidar["codes"] = nlohmann::json::array();
			for(const uint32_t code : codes)
			{
				if(code == 0)
					continue;
				std::ostringstream s;
				s << "0x" << std::hex << std::uppercase << std::setw(8) << std::setfill('0') << code;
				lidar["codes"].push_back(s.str());
			}
			arrayHms.push_back(lidar);
		}
		data["multi"]["hms"] = arrayHms;
	}

	auto array = nlohmann::json::array();
	for(auto& timestamp : m_handleToLastTimestamp)
	{
		array.push_back(timestamp.second);
	}
	data["multi"]["timestamps"] = array;

	auto arraysn = nlohmann::json::array();
	for(auto& sn : m_serialNumbers)
	{
		arraysn.push_back(sn);
	}
	data["multi"]["sn"] = arraysn;

	if(m_bufferLivoxPtr)
	{
		data["buffers"]["point"]["counter"] = m_bufferLivoxPtr->size();
	}
	else
	{
		data["buffers"]["point"]["counter"] = "NULL";
	}
	if(m_bufferIMUPtr)
	{
		data["buffers"]["IMU"]["counter"] = m_bufferIMUPtr->size();
	}
	else
	{
		data["buffers"]["IMU"]["counter"] = "NULL";
	}
	return data;
}

void LivoxClient::startLog()
{
	std::lock_guard<std::mutex> lcK1(m_bufferLidarMutex);
	std::lock_guard<std::mutex> lcK2(m_bufferImuMutex);
	m_bufferLivoxPtr = std::make_shared<LidarPointsBuffer>();
	m_bufferIMUPtr = std::make_shared<LidarIMUBuffer>();
}

void LivoxClient::stopLog()
{
	std::lock_guard<std::mutex> lcK1(m_bufferLidarMutex);
	std::lock_guard<std::mutex> lcK2(m_bufferImuMutex);
	m_bufferLivoxPtr = nullptr;
	m_bufferIMUPtr = nullptr;
}

std::pair<LidarPointsBufferPtr, LidarIMUBufferPtr> LivoxClient::retrieveData()
{
	std::lock_guard<std::mutex> lck1(m_bufferLidarMutex);
	std::lock_guard<std::mutex> lck2(m_bufferImuMutex);
	LidarPointsBufferPtr returnPointerLidar{std::make_shared<LidarPointsBuffer>()};
	LidarIMUBufferPtr returnPointerImu{std::make_shared<LidarIMUBuffer>()};
	std::swap(m_bufferIMUPtr, returnPointerImu);
	std::swap(m_bufferLivoxPtr, returnPointerLidar);
	return std::pair<LidarPointsBufferPtr, LidarIMUBufferPtr>(returnPointerLidar, returnPointerImu);
}
void LivoxClient::testThread()
{
	std::this_thread::sleep_for(std::chrono::milliseconds(1000));
	std::cout << "Livox periodical watch thread" << std::endl;

	while(!isDone)
	{
		std::this_thread::sleep_for(std::chrono::milliseconds(1000));

		std::lock_guard<std::mutex> lcK(this->m_lidarInfoMutex);
		for(auto& it : this->m_handleToSerialNumber)
		{
			const auto& handle = it.first;
			QueryLivoxLidarInternalInfo(handle, &LivoxClient::QueryInternalInfoCallback, this);

			// wakey wakey sleepy head - if lidar is sleeping, wake it up
			if(auto it = m_LivoxLidarWorkMode.find(handle); it != m_LivoxLidarWorkMode.end())
			{
				if(it->second != kLivoxLidarNormal)
				{
					std::cout << "wakey wakey lidar with handle" << it->first << std::endl;
					SetLivoxLidarWorkMode(handle, kLivoxLidarNormal, &LivoxClient::WorkModeCallback, this);
				}
			}
		}
	}
}
bool LivoxClient::startListener(const std::string& interfaceIp)
{
	constexpr char configFn[] = "/tmp/config.json";

	std::string fillInConfig(LivoxClient::config);
	fillInConfig = ReplaceAll(fillInConfig, "${HOSTIP}", interfaceIp);

	std::ofstream configFile(configFn);
	configFile << fillInConfig;
	configFile.close();
	init_succes = LivoxLidarSdkInit(configFn);
	if(!init_succes)
	{
		return false;
	}
	SetLivoxLidarPointCloudCallBack(PointCloudCallback, (void*)this);
	SetLivoxLidarImuDataCallback(ImuDataCallback, (void*)this);
	SetLivoxLidarInfoChangeCallback(LidarInfoChangeCallback, (void*)this);

	m_livoxWatchThread = std::thread(&LivoxClient::testThread, this);
	return true;
}

union ToUint64
{
	uint64_t data;
	uint8_t array[8];
};

void LivoxClient::saveTimeStamp(LivoxClient* client, uint64_t timestamp)
{
	assert(client);
	std::lock_guard<std::mutex> lcK(client->m_timestampMutex);
	client->m_timestamp = timestamp;

	if(client->m_sessionStart != std::nullopt)
	{
		client->m_elapsed = client->m_timestamp - client->m_sessionStart.value();
	}
	using namespace std::chrono;
	const auto now = system_clock::now();
	auto duration = now.time_since_epoch();
	double tp = std::chrono::duration<double>(duration).count();
	client->m_time_diff = std::abs(tp - double(client->m_timestamp) / 1e9);
}

void LivoxClient::PointCloudCallback(uint32_t handle, const uint8_t dev_type, LivoxLidarEthernetPacket* data, void* client_data)
{
	if(data == nullptr || client_data == nullptr)
	{
		return;
	}

	LivoxClient* this_ptr = (LivoxClient*)client_data;

	const int64_t arrivalNs = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
	this_ptr->m_lastPointPacketSteadyNs.store(arrivalNs);
	this_ptr->m_recivedPointMessages[handle]++;
	const auto laser_id = this_ptr->handleToLidarId(handle);
	if(laser_id < kMaxLidars)
		this_ptr->m_packetsPerLidar[laser_id].fetch_add(1, std::memory_order_relaxed);
	//  printf("point cloud handle: %u, data_num: %d, data_type: %d, length: %d, frame_counter: %d\n",
	//         handle, data->dot_num, data->data_type, data->length, data->frame_cnt);

	if(data->data_type == kLivoxLidarCartesianCoordinateHighData)
	{
		LivoxLidarCartesianHighRawPoint* p_point_data = (LivoxLidarCartesianHighRawPoint*)data->data;
		std::lock_guard<std::mutex> lcK(this_ptr->m_bufferLidarMutex);
		ToUint64 toUint64;
		std::memcpy(toUint64.array, data->timestamp, sizeof(uint64_t));
		{
			const auto& timestamp = toUint64.data;
			saveTimeStamp(this_ptr, timestamp);
			this_ptr->m_handleToLastTimestamp[handle] = toUint64.data;
			this_ptr->m_handleToClockOffset[handle] = {static_cast<int64_t>(timestamp) - arrivalNs, arrivalNs};
		}

		if(this_ptr->m_bufferLivoxPtr == nullptr)
		{
			return;
		}
		auto& buffer = this_ptr->m_bufferLivoxPtr;
		// buffer->resize(buffer->size() + data->dot_num);
		for(uint32_t i = 0; i < data->dot_num; i++)
		{
			LidarPoint point;
			point.x = 0.001 * p_point_data[i].x;
			point.y = 0.001 * p_point_data[i].y;
			point.z = 0.001 * p_point_data[i].z;
			point.intensity = p_point_data[i].reflectivity;
			point.tag = p_point_data[i].tag;
			point.laser_id = laser_id;
			point.timestamp =
				toUint64.data + static_cast<uint64_t>(i) * (double(data->time_interval * 100) / data->dot_num); //unit for interval is 0.1 us = 100 ns
			if(point.timestamp > 0 && (point.x != 0 || point.y != 0 || point.z != 0))
			{
				buffer->push_back(point);
			}
		}
	}
	else if(data->data_type == kLivoxLidarCartesianCoordinateLowData)
	{
		LivoxLidarCartesianLowRawPoint* p_point_data = (LivoxLidarCartesianLowRawPoint*)data->data;
	}
	else if(data->data_type == kLivoxLidarSphericalCoordinateData)
	{
		LivoxLidarSpherPoint* p_point_data = (LivoxLidarSpherPoint*)data->data;
	}
}

bool LivoxClient::isSynced()
{
	std::lock_guard<std::mutex> lcK(m_lidarInfoMutex);
	if(m_LivoxLidarTimeSync.empty())
	{
		return false;
	}

	for(auto& [handle, mode] : m_LivoxLidarTimeSync)
	{
		if(mode <= 0)
		{
			const auto sn = m_handleToSerialNumber.at(handle);
			std::cout << "Time sync mode is  " << mode << " for " << sn << std::endl;
			return false;
		}
	}
	return true;
}

bool LivoxClient::isDataFlowing() const
{
	const int64_t last = m_lastPointPacketSteadyNs.load();
	if(last == 0)
	{
		return false;
	}
	const int64_t now = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
	return std::chrono::nanoseconds(now - last) < kDataFlowTimeout;
}

void LivoxClient::ImuDataCallback(uint32_t handle, const uint8_t dev_type, LivoxLidarEthernetPacket* data, void* client_data)
{
	if(data == nullptr || client_data == nullptr)
	{
		return;
	}
	auto now = std::chrono::system_clock::now();
	auto duration = now.time_since_epoch();
	auto millis = std::chrono::duration_cast<std::chrono::milliseconds>(duration);

	LivoxClient* this_ptr = (LivoxClient*)client_data;
	// std::cout << "m_time_diff " <<this_ptr->m_time_diff << std::endl;

	if(data->data_type == kLivoxLidarImuData)
	{
		const auto laser_id = this_ptr->handleToLidarId(handle);
		this_ptr->m_recivedImuMsgs[handle]++;
		LivoxLidarImuRawPoint* p_imu_data = (LivoxLidarImuRawPoint*)data->data;
		std::lock_guard<std::mutex> lcK(this_ptr->m_bufferImuMutex);
		ToUint64 toUint64;
		std::memcpy(toUint64.array, data->timestamp, sizeof(uint64_t));
		saveTimeStamp(this_ptr, toUint64.data);

		if(this_ptr->m_bufferIMUPtr == nullptr)
		{
			return;
		}
		auto& buffer = this_ptr->m_bufferIMUPtr;
		// buffer->resize(buffer->size() + 1);
		LidarIMU point;
		point.acc_x = p_imu_data->acc_x;
		point.acc_y = p_imu_data->acc_y;
		point.acc_z = p_imu_data->acc_z;
		point.gyro_x = p_imu_data->gyro_x;
		point.gyro_y = p_imu_data->gyro_y;
		point.gyro_z = p_imu_data->gyro_z;

		point.timestamp = toUint64.data;
		point.laser_id = laser_id;
		point.epoch_time = millis.count();
		if(point.timestamp > 0)
		{
			buffer->push_back(point);
		}
	}
}

void LivoxClient::WorkModeCallback(livox_status status, uint32_t handle, LivoxLidarAsyncControlResponse* response, void* client_data)
{
	if(response == nullptr)
	{
		return;
	}
	printf("WorkModeCallack, status:%u, handle:%u, ret_code:%u, error_key:%u", status, handle, response->ret_code, response->error_key);
}

void LivoxClient::RebootCallback(livox_status status, uint32_t handle, LivoxLidarRebootResponse* response, void* client_data)
{
	if(response == nullptr)
	{
		return;
	}
	printf("RebootCallback, status:%u, handle:%u, ret_code:%u", status, handle, response->ret_code);
}

void LivoxClient::SetIpInfoCallback(livox_status status, uint32_t handle, LivoxLidarAsyncControlResponse* response, void* client_data)
{
	if(response == nullptr)
	{
		return;
	}
	printf("LivoxLidarIpInfoCallback, status:%u, handle:%u, ret_code:%u, error_key:%u", status, handle, response->ret_code, response->error_key);

	if(response->ret_code == 0 && response->error_key == 0)
	{
		LivoxLidarRequestReboot(handle, RebootCallback, nullptr);
	}
}

void LivoxClient::QueryInternalInfoCallback(livox_status status, uint32_t handle, LivoxLidarDiagInternalInfoResponse* response, void* client_data)
{
	if(status != kLivoxLidarStatusSuccess)
	{
		printf("Query lidar internal info failed.\n");
		LivoxClient* this_ptr = (LivoxClient*)(client_data);
		assert(this_ptr);
		std::lock_guard<std::mutex> lcK(this_ptr->m_lidarInfoMutex);
		this_ptr->m_LivoxLidarWorkMode[handle] = -1;
		return;
	}

	if(response == nullptr)
	{
		return;
	}

	uint8_t host_point_ipaddr[4]{0};
	uint16_t host_point_port = 0;
	uint16_t lidar_point_port = 0;

	uint8_t host_imu_ipaddr[4]{0};
	uint16_t host_imu_data_port = 0;
	uint16_t lidar_imu_data_port = 0;

	uint16_t off = 0;
	for(uint8_t i = 0; i < response->param_num; ++i)
	{
		LivoxLidarKeyValueParam* kv = (LivoxLidarKeyValueParam*)&response->data[off];
		if(kv->key == kKeyLidarPointDataHostIPCfg)
		{
			memcpy(host_point_ipaddr, &(kv->value[0]), sizeof(uint8_t) * 4);
			memcpy(&(host_point_port), &(kv->value[4]), sizeof(uint16_t));
			memcpy(&(lidar_point_port), &(kv->value[6]), sizeof(uint16_t));
		}
		else if(kv->key == kKeyLidarImuHostIPCfg)
		{
			memcpy(host_imu_ipaddr, &(kv->value[0]), sizeof(uint8_t) * 4);
			memcpy(&(host_imu_data_port), &(kv->value[4]), sizeof(uint16_t));
			memcpy(&(lidar_imu_data_port), &(kv->value[6]), sizeof(uint16_t));
		}
		else if(kv->key == kKeyWorkMode)
		{
			LivoxClient* this_ptr = (LivoxClient*)(client_data);
			assert(this_ptr);
			std::lock_guard<std::mutex> lcK(this_ptr->m_lidarInfoMutex);
			this_ptr->m_LivoxLidarWorkMode[handle] = static_cast<LivoxLidarWorkMode>(kv->value[0]);
		}
		else if(kv->key == kKeyTimeSyncType)
		{
			LivoxClient* this_ptr = (LivoxClient*)(client_data);
			assert(this_ptr);
			std::lock_guard<std::mutex> lcK(this_ptr->m_lidarInfoMutex);
			this_ptr->m_LivoxLidarTimeSync[handle] = static_cast<uint8_t>(kv->value[0]);
		}
		else if(kv->key == kKeyHmsCode)
		{
			std::array<uint32_t, 8> codes{};
			std::memcpy(codes.data(), &(kv->value[0]), std::min<size_t>(kv->length, sizeof(codes)));
			LivoxClient* this_ptr = (LivoxClient*)(client_data);
			assert(this_ptr);
			std::lock_guard<std::mutex> lcK(this_ptr->m_lidarInfoMutex);
			this_ptr->m_hmsCodes[handle] = codes;
		}
		off += sizeof(uint16_t) * 2;
		off += kv->length;
	}

	printf("Host point cloud ip addr:%u.%u.%u.%u, host point cloud port:%u, lidar point cloud "
		   "port:%u.\n",
		   host_point_ipaddr[0],
		   host_point_ipaddr[1],
		   host_point_ipaddr[2],
		   host_point_ipaddr[3],
		   host_point_port,
		   lidar_point_port);

	printf("Host imu ip addr:%u.%u.%u.%u, host imu port:%u, lidar imu port:%u.\n",
		   host_imu_ipaddr[0],
		   host_imu_ipaddr[1],
		   host_imu_ipaddr[2],
		   host_imu_ipaddr[3],
		   host_imu_data_port,
		   lidar_imu_data_port);
}

void LivoxClient::LidarInfoChangeCallback(const uint32_t handle, const LivoxLidarInfo* info, void* client_data)
{
	if(info == nullptr)
	{
		printf("lidar info change callback failed, the info is nullptr.\n");
		return;
	}
	printf("LidarInfoChangeCallback Lidar handle: %u SN: %s\n", handle, info->sn);
	assert(client_data);
	SetLivoxLidarWorkMode(handle, kLivoxLidarNormal, &LivoxClient::WorkModeCallback, client_data);

	QueryLivoxLidarInternalInfo(handle, &LivoxClient::QueryInternalInfoCallback, client_data);
	LivoxClient* this_ptr = (LivoxClient*)(client_data);
	if(this_ptr)
	{
		std::lock_guard<std::mutex> lcK(this_ptr->m_lidarInfoMutex);
		this_ptr->m_LivoxLidarInfo[handle] = *info;
		this_ptr->m_recivedImuMsgs[handle] = 0;
		this_ptr->m_recivedPointMessages[handle] = 0;
		this_ptr->m_handleToLastTimestamp[handle] = 0;
		const std::string sn(info->sn);
		this_ptr->m_handleToSerialNumber[handle] = sn;
		this_ptr->m_serialNumbers.insert(sn);
		std::cout << " **** Adding lidar " << sn << " handle " << handle << std::endl;
	}
}
double LivoxClient::getTimestamp()
{
	std::lock_guard<std::mutex> lcK(m_timestampMutex);
	return double(m_timestamp) / 1e9;
}

double LivoxClient::getSessionDuration()
{
	std::lock_guard<std::mutex> lcK(m_timestampMutex);
	return double(m_elapsed) / 1e9;
}

double LivoxClient::getSessionStart()
{
	std::lock_guard<std::mutex> lcK(m_timestampMutex);
	if(m_sessionStart.has_value())
	{
		return double(*m_sessionStart) / 1e9;
	}
	return -1;
}

void LivoxClient::initializeDuration()
{
	std::lock_guard<std::mutex> lcK(m_timestampMutex);
	if(m_sessionStart == std::nullopt)
	{
		m_sessionStart = m_timestamp;
	}
}

std::unordered_map<uint32_t, std::string> LivoxClient::getSerialNumberToLidarIdMapping() const
{
	std::lock_guard<std::mutex> lcK(m_lidarInfoMutex);
	std::unordered_map<uint32_t, std::string> ret;
	for(auto& [handle, info] : m_LivoxLidarInfo)
	{
		uint16_t id = handleToLidarId(handle);
		ret[id] = info.sn;
	}
	return ret;
}

std::optional<int> LivoxClient::detectedLidarCount() const
{
	std::lock_guard<std::mutex> lcK(m_lidarInfoMutex);
	return static_cast<int>(m_LivoxLidarInfo.size());
}

std::map<uint16_t, uint64_t> LivoxClient::getPacketCounters() const
{
	std::lock_guard<std::mutex> lcK(m_lidarInfoMutex);
	std::map<uint16_t, uint64_t> counters;
	for(const auto& [handle, sn] : m_handleToSerialNumber)
	{
		const uint16_t id = handleToLidarId(handle);
		if(id < kMaxLidars)
			counters[id] = m_packetsPerLidar[id].load(std::memory_order_relaxed);
	}
	return counters;
}

std::vector<std::string> LivoxClient::getHealthWarnings() const
{
	std::lock_guard<std::mutex> lcK(m_lidarInfoMutex);
	std::vector<std::string> warnings;
	for(const auto& [handle, codes] : m_hmsCodes)
	{
		for(const uint32_t code : codes)
		{
			if(code == 0)
				continue;
			// Byte 3-2: abnormal ID, byte 0: level (1 info, 2 warning, 3 error, 4 fatal)
			const std::string text = hmsText(static_cast<uint16_t>(code >> 16), static_cast<uint8_t>(code & 0xFF));
			if(text.empty())
				continue;
			const std::string warning = "LIDAR " + std::to_string(handleToLidarId(handle)) + " " + text;
			if(std::find(warnings.begin(), warnings.end(), warning) == warnings.end())
				warnings.push_back(warning);
		}
	}
	return warnings;
}

std::optional<double> LivoxClient::getClockSpread() const
{
	const int64_t nowNs = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
	std::lock_guard<std::mutex> lcK(m_bufferLidarMutex);
	std::optional<int64_t> lowest, highest;
	int lidars = 0;
	for(const auto& [handle, offset] : m_handleToClockOffset)
	{
		const auto& [clockOffset, arrivalNs] = offset;
		if(nowNs - arrivalNs > 1000000000LL)
			continue; // this lidar is not sending; NO DATA reports it
		lowest = std::min(lowest.value_or(clockOffset), clockOffset);
		highest = std::max(highest.value_or(clockOffset), clockOffset);
		++lidars;
	}
	if(lidars < 2)
		return std::nullopt;
	return double(*highest - *lowest) / 1e9;
}

uint16_t LivoxClient::handleToLidarId(uint32_t handle) const
{
	auto it = m_handleToSerialNumber.find(handle);
	if(it != m_handleToSerialNumber.end())
	{
		const auto& sn = it->second;
		auto it2 = m_serialNumbers.find(sn);
		return std::distance(m_serialNumbers.begin(), it2);
	}

	return 255;
}

} // namespace mandeye