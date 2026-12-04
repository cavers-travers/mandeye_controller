#pragma once

#include "hardware_common.h"
#include <map>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <termios.h>
#include <vector>

namespace hardware
{
inline constexpr const char* DeviceConfigPath = "/etc/mandeye/device.json";

struct Button
{
	int gpio;
	GPIO::GPIO_PULL pull;
};

struct FakePpsOutput
{
	int gpio;
	std::string uart;
};

struct SerialInput
{
	std::string uart;
	int baud;
};

struct SlavePpsInput
{
	SerialInput serial;
	std::string device;
};

struct Operation
{
	bool benchmarkUsb;
	bool waitForLidarSync;
	bool autostartRecording;
	int stopPresses;
	bool beepOnLaz;
	bool restartOnUsbError;
};

struct DeviceConfig
{
	std::string path;
	nlohmann::json document;
	std::string name;
	std::string gpiochip;
	std::map<LED, int> leds;
	std::map<BUTTON, Button> buttons;
	std::optional<SerialInput> gnss;
	std::vector<FakePpsOutput> fakePps;
	std::optional<SlavePpsInput> slavePps;
	Operation operation;
};

DeviceConfig readDeviceConfig(const std::string& path = DeviceConfigPath);
speed_t serialSpeed(int baud);
std::optional<SlavePpsInput> effectiveSlavePps(const DeviceConfig& device);
} // namespace hardware
