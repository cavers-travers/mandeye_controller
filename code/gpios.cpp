#include <cerrno>
#include <cstring>
#include <gpiod.h>
#include <gpios.h>
#include <iostream>
namespace mandeye
{
using namespace hardware;
using namespace GPIO;
bool GpioClient::ButtonData::GetButtonState(const GpioClient::ButtonData& button)
{
	if(button.m_line == nullptr)
	{
		return false;
	}
	int rawButtonState = gpiod_line_get_value(button.m_line);
	if(button.m_pullMode == GPIO::GPIO_PULL::UP)
	{
		return rawButtonState == 0;
	}
	else
	{
		return rawButtonState == 1;
	}
}
GpioClient::GpioClient(const DeviceConfig& device, bool sim)
	: m_useSimulatedGPIO(sim)
{
	// Closing the chip also releases its lines if a later request fails.
	std::unique_ptr<gpiod_chip, decltype(&gpiod_chip_close)> chip(nullptr, gpiod_chip_close);
	if(!sim && (!device.leds.empty() || !device.buttons.empty()))
	{
		std::cout << "Opening GPIO chip " << device.gpiochip << std::endl;
		// Accepts a path, a gpiochipN name or a stable label such as pinctrl-rp1.
		chip.reset(gpiod_chip_open_lookup(device.gpiochip.c_str()));
		if(!chip)
			throw std::runtime_error(device.gpiochip + ": GPIO chip not found (" + std::strerror(errno) +
									 "); compare with the labels listed by gpiodetect");
	}
	auto lineError = [&](const std::string& role, int gpio) {
		return std::runtime_error(device.gpiochip + " GPIO " + std::to_string(gpio) + " (" + role + "): " + std::strerror(errno));
	};
	for(const auto& [id, pin] : device.leds)
	{
		const auto& name = LedToName.at(id);
		auto& led = m_ledGpio[id];
		led.m_name = name;
		led.m_pin = pin;
		if(chip)
		{
			led.m_line = gpiod_chip_get_line(chip.get(), led.m_pin);
			if(!led.m_line || gpiod_line_request_output(led.m_line, name.c_str(), 0) < 0)
				throw lineError(name, led.m_pin);
		}
	}
	for(const auto& [id, wiring] : device.buttons)
	{
		const auto& name = ButtonToName.at(id);
		auto& button = m_buttons[id];
		button.m_name = name;
		button.m_pin = wiring.gpio;
		button.m_pullMode = wiring.pull;
		if(chip)
		{
			int flags = GPIOD_LINE_REQUEST_FLAG_BIAS_DISABLE;
			if(button.m_pullMode == GPIO_PULL::UP)
				flags = GPIOD_LINE_REQUEST_FLAG_BIAS_PULL_UP;
			else if(button.m_pullMode == GPIO_PULL::DOWN)
				flags = GPIOD_LINE_REQUEST_FLAG_BIAS_PULL_DOWN;
			button.m_line = gpiod_chip_get_line(chip.get(), button.m_pin);
			if(!button.m_line || gpiod_line_request_input_flags(button.m_line, name.c_str(), flags) < 0)
				throw lineError(name, button.m_pin);
		}
	}
	m_chip = chip.release();

	for(auto& [buttonID, ButtonName] : ButtonToName)
	{
		addButtonCallback(buttonID, "DBG" + ButtonName, [this, name = ButtonName]() {
			setLed(LED::BUZZER, true);
			std::this_thread::sleep_for(std::chrono::milliseconds(100));
			setLed(LED::BUZZER, false);
			std::cout << "Button :  " << name << std::endl;
		});
	}

	m_gpioReadBackThread = std::thread([this]() {
		while(m_running)
		{
			for(auto& [buttonID, buttonData] : m_buttons)
			{
				Callbacks callbacks;
				{
					std::lock_guard<std::mutex> lock(m_lock);
					if(ButtonData::GetButtonState(buttonData))
					{
						if(++buttonData.m_pressedTime == ButtonData::DEBOUNCE_TIME)
						{
							buttonData.m_pressed = true;
							callbacks = buttonData.m_callbacks;
						}
					}
					else
					{
						if(buttonData.m_pressed)
							callbacks = buttonData.m_releaseCallbacks;
						buttonData.m_pressed = false;
						buttonData.m_pressedTime = 0;
					}
				}
				for(const auto& [name, callback] : callbacks)
					callback();
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(25));
		}
	});
}
GpioClient::~GpioClient()
{
	if(m_gpioReadBackThread.joinable())
	{
		m_running.store(false);
		m_gpioReadBackThread.join();
	}
	if(m_chip)
	{
		for(auto& [led, ledData] : m_ledGpio)
		{
			if(ledData.m_line)
			{
				gpiod_line_release(ledData.m_line);
			}
		}
		for(auto& [button, buttonData] : m_buttons)
		{
			if(buttonData.m_line)
			{
				gpiod_line_release(buttonData.m_line);
			}
		}
		gpiod_chip_close(m_chip);
	}
}

nlohmann::json GpioClient::produceStatus()
{
	nlohmann::json data;
	std::lock_guard<std::mutex> lck{m_lock};
	for(const auto& [ledid, ledname] : LedToName)
	{
		auto it = m_ledGpio.find(ledid);
		if(it != m_ledGpio.end())
			data["leds"][ledname] = it->second.m_state;
		else
			data["leds"][ledname] = "NA";
	}

	for(const auto& [buttonid, buttonname] : ButtonToName)
	{

		auto it = m_buttons.find(buttonid);
		if(it != m_buttons.end())
		{
			data["buttons"][buttonname] = it->second.m_pressed;
		}
		else
		{
			data["buttons"][buttonname] = "NA";
		}
	}
	return data;
}

void GpioClient::setLed(LED led, bool state)
{
	const auto it = m_ledGpio.find(led);
	if(it != m_ledGpio.end())
		setLed(it->second, state);
}

void GpioClient::setLed(LedData& led, bool state)
{
	std::lock_guard<std::mutex> lck{m_lock};
	led.m_state = state;
	if(!m_useSimulatedGPIO && led.m_line)
	{
		gpiod_line_set_value(led.m_line, state ? 1 : 0);
	}
}

void GpioClient::addButtonCallback(hardware::BUTTON btn, const std::string& callbackName, const std::function<void()>& callback)
{
	std::lock_guard<std::mutex> lck{m_lock};
	auto it = m_buttons.find(btn);

	if(it != m_buttons.end())
		it->second.m_callbacks[callbackName] = callback;
}

void GpioClient::addButtonReleaseCallback(hardware::BUTTON btn, const std::string& callbackName, const std::function<void()>& callback)
{
	std::lock_guard<std::mutex> lck{m_lock};
	auto it = m_buttons.find(btn);

	if(it != m_buttons.end())
		it->second.m_releaseCallbacks[callbackName] = callback;
}

void GpioClient::beep(const std::vector<int>& durations)
{
	const auto buzzer = m_ledGpio.find(LED::BUZZER);
	if(!m_useSimulatedGPIO && buzzer != m_ledGpio.end())
	{
		bool isOn = false;
		auto& buzzerGpio = buzzer->second;
		for(auto& duration : durations)
		{
			const auto sleepDuration = std::chrono::milliseconds(duration);
			if(!isOn)
			{
				setLed(buzzerGpio, true);
				std::this_thread::sleep_for(sleepDuration);
				isOn = true;
			}
			else
			{
				setLed(buzzerGpio, false);
				std::this_thread::sleep_for(sleepDuration);
				isOn = false;
			}
		}
		// make sure that is off;
		setLed(buzzerGpio, false);
	}
}

} // namespace mandeye
