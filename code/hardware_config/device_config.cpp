#include "device_config.h"
#include <algorithm>
#include <charconv>
#include <cstdlib>
#include <fstream>
#include <limits>
#include <stdexcept>

namespace hardware
{
namespace
{
// Keep the JSON path alongside each value so errors name the field the operator must edit.
struct Field
{
	const nlohmann::json& value;
	std::string path;

	[[noreturn]] void error(const std::string& message) const
	{
		throw std::runtime_error((path.empty() ? "/" : path) + ": " + message);
	}

	Field member(const std::string& key) const
	{
		if(!value.contains(key))
			throw std::runtime_error(path + "/" + key + ": missing required field");
		return {value.at(key), path + "/" + key};
	}

	void object(std::initializer_list<std::string> keys) const
	{
		if(!value.is_object())
			error("expected an object");
		for(const auto& item : value.items())
		{
			if(std::find(keys.begin(), keys.end(), item.key()) == keys.end())
				throw std::runtime_error(path + "/" + item.key() + ": unknown field");
		}
	}

	std::string string() const
	{
		if(!value.is_string())
			error("expected a string");
		auto result = value.get<std::string>();
		if(result.empty() || result.find('\0') != std::string::npos)
			error("expected a non-empty string without NUL characters");
		return result;
	}

	std::string devicePath() const
	{
		auto result = string();
		if(result.front() != '/')
			error("expected an absolute device path");
		return result;
	}

	// Kernels renumber /dev/gpiochipN between releases (the Pi 5 header has been 4, 0 and 15),
	// so a stable chip label such as "pinctrl-rp1" is accepted as well as a device path.
	std::string gpioChip() const
	{
		auto result = string();
		if(result.front() != '/' && result.find_first_of(" \t\r\n/") != std::string::npos)
			error("expected a /dev/gpiochipN path or a GPIO chip label such as pinctrl-rp1 (see gpiodetect)");
		return result;
	}

	int integer() const
	{
		if(!value.is_number_integer() || value < 0 || value > std::numeric_limits<int>::max())
			error("expected a non-negative integer in range");
		return value.get<int>();
	}

	bool boolean() const
	{
		if(!value.is_boolean())
			error("expected true or false");
		return value.get<bool>();
	}
};

const std::map<int, speed_t> baudRates = {
	{4800, B4800}, {9600, B9600}, {19200, B19200}, {38400, B38400}, {57600, B57600}, {115200, B115200}, {230400, B230400}};

int checkedBaud(int baud, const std::string& path)
{
	if(baudRates.count(baud) == 0)
		throw std::runtime_error(path + ": unsupported baud rate " + std::to_string(baud));
	return baud;
}

SerialInput readSerial(const Field& field)
{
	const Field baud = field.member("baud");
	return {field.member("uart").devicePath(), checkedBaud(baud.integer(), baud.path)};
}

DeviceConfig parseDevice(nlohmann::json document, const std::string& path)
{
	DeviceConfig result{};
	result.path = path;
	result.document = std::move(document);
	const Field root{result.document, ""};
	root.object({"name", "gpiochip", "leds", "buttons", "gnss", "fake_pps", "slave_pps", "operation"});
	result.name = root.member("name").string();
	result.gpiochip = root.member("gpiochip").gpioChip();

	std::map<int, std::string> usedPins;
	auto gpio = [&](const Field& field) {
		const int pin = field.integer();
		auto [it, inserted] = usedPins.emplace(pin, field.path);
		if(!inserted)
			field.error("GPIO " + std::to_string(pin) + " is already assigned to " + it->second);
		return pin;
	};

	const Field leds = root.member("leds");
	leds.object({"stationary", "write", "continuous", "buzzer"});
	const std::pair<LED, const char*> ledRoles[] = {{LED::LED_GPIO_STOP_SCAN, "stationary"},
													{LED::LED_GPIO_COPY_DATA, "write"},
													{LED::LED_GPIO_CONTINOUS_SCANNING, "continuous"},
													{LED::BUZZER, "buzzer"}};
	for(const auto& [id, key] : ledRoles)
	{
		const auto field = leds.member(key);
		if(!field.value.is_null())
			result.leds.emplace(id, gpio(field));
	}

	const Field buttons = root.member("buttons");
	buttons.object({"stationary", "continuous"});
	const std::pair<BUTTON, const char*> buttonRoles[] = {{BUTTON::BUTTON_STOP_SCAN, "stationary"},
														  {BUTTON::BUTTON_CONTINOUS_SCANNING, "continuous"}};
	for(const auto& [id, key] : buttonRoles)
	{
		const auto field = buttons.member(key);
		if(field.value.is_null())
			continue;
		field.object({"gpio", "pull"});
		const auto pull = field.member("pull");
		const std::map<std::string, GPIO::GPIO_PULL> modes{
			{"up", GPIO::GPIO_PULL::UP}, {"down", GPIO::GPIO_PULL::DOWN}, {"off", GPIO::GPIO_PULL::OFF}};
		auto it = modes.find(pull.string());
		if(it == modes.end())
			pull.error("expected up, down or off");
		result.buttons.emplace(id, Button{gpio(field.member("gpio")), it->second});
	}

	const Field gnss = root.member("gnss");
	if(!gnss.value.is_null())
	{
		gnss.object({"uart", "baud"});
		result.gnss = readSerial(gnss);
	}

	const Field outputs = root.member("fake_pps");
	if(!outputs.value.is_array())
		outputs.error("expected an array of GPIO/UART pairs");
	std::map<std::string, std::string> usedUarts;
	auto claimUart = [&](const Field& field) {
		auto uart = field.devicePath();
		auto [it, inserted] = usedUarts.emplace(uart, field.path);
		if(!inserted)
			field.error(uart + " is already assigned to " + it->second);
		return uart;
	};
	if(result.gnss)
		claimUart(gnss.member("uart"));
	for(size_t i = 0; i < outputs.value.size(); ++i)
	{
		Field output{outputs.value.at(i), outputs.path + "/" + std::to_string(i)};
		output.object({"gpio", "uart"});
		result.fakePps.push_back({gpio(output.member("gpio")), claimUart(output.member("uart"))});
	}

	const Field slave = root.member("slave_pps");
	if(!slave.value.is_null())
	{
		slave.object({"uart", "baud", "device"});
		claimUart(slave.member("uart"));
		result.slavePps = SlavePpsInput{readSerial(slave), slave.member("device").devicePath()};
	}

	const Field op = root.member("operation");
	op.object({"benchmark_usb", "wait_for_lidar_sync", "autostart_recording", "stop_presses", "beep_on_laz", "restart_on_usb_error"});
	const Field presses = op.member("stop_presses");
	const int stopPresses = presses.integer();
	if(stopPresses != 1 && stopPresses != 3)
		presses.error("expected 1 or 3");
	result.operation = {op.member("benchmark_usb").boolean(),
						op.member("wait_for_lidar_sync").boolean(),
						op.member("autostart_recording").boolean(),
						stopPresses,
						op.member("beep_on_laz").boolean(),
						op.member("restart_on_usb_error").boolean()};
	return result;
}
} // namespace

DeviceConfig readDeviceConfig(const std::string& path)
{
	std::ifstream input(path);
	if(!input)
		throw std::runtime_error(path + ": cannot read device configuration");
	try
	{
		return parseDevice(nlohmann::json::parse(input), path);
	}
	catch(const std::exception& e)
	{
		throw std::runtime_error(path + ": " + e.what());
	}
}

speed_t serialSpeed(int baud)
{
	return baudRates.at(baud);
}

std::optional<SlavePpsInput> effectiveSlavePps(const DeviceConfig& device)
{
	const char* uart = std::getenv("SLAVE_PPS_UART_PORT");
	const char* rate = std::getenv("SLAVE_PPS_UART_BAUD_RATE");
	const char* pps = std::getenv("SLAVE_PPS_DEVICE");
	if(!uart && !rate && !pps)
		return device.slavePps;

	// Old systemd overrides can set any subset of these three variables.
	// Use the original fallbacks only when an operator has supplied an override.
	auto input = device.slavePps.value_or(SlavePpsInput{{device.fakePps.empty() ? "/dev/ttyAMA1" : device.fakePps.front().uart, 9600}, "/dev/pps0"});
	if(uart)
	{
		if(*uart != '/')
			throw std::runtime_error("SLAVE_PPS_UART_PORT: expected an absolute device path");
		input.serial.uart = uart;
	}
	if(pps)
	{
		if(*pps != '/')
			throw std::runtime_error("SLAVE_PPS_DEVICE: expected an absolute device path");
		input.device = pps;
	}
	if(rate)
	{
		std::string value(rate);
		int baud = 0;
		const auto parsed = std::from_chars(value.data(), value.data() + value.size(), baud);
		if(parsed.ec != std::errc{} || parsed.ptr != value.data() + value.size())
			throw std::runtime_error("SLAVE_PPS_UART_BAUD_RATE: expected a baud rate integer");
		input.serial.baud = checkedBaud(baud, "SLAVE_PPS_UART_BAUD_RATE");
	}
	return input;
}
} // namespace hardware
