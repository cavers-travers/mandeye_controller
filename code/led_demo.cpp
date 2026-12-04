#include <chrono>
#include <gpios.h>
#include <iostream>
#include <thread>

int main()
try
{
	const auto device = hardware::readDeviceConfig();
	using namespace hardware;
	std::cout << "led_demo" << std::endl;
	std::cout << device.name << std::endl;

	std::shared_ptr<mandeye::GpioClient> gpioClientPtr;

	gpioClientPtr = std::make_shared<mandeye::GpioClient>(device, false);
	for(int i = 0; i < 1000; i++)
	{
		std::cout << "iteration " << i + 1 << std::endl;
		std::cout << "LED_GPIO_STOP_SCAN ON" << std::endl;
		gpioClientPtr->setLed(LED::LED_GPIO_STOP_SCAN, true);
		std::this_thread::sleep_for(std::chrono::milliseconds(1000));
		std::cout << "LED_GPIO_COPY_DATA ON" << std::endl;
		gpioClientPtr->setLed(LED::LED_GPIO_COPY_DATA, true);
		std::this_thread::sleep_for(std::chrono::milliseconds(1000));
		std::cout << "LED_GPIO_CONTINOUS_SCANNING ON" << std::endl;
		gpioClientPtr->setLed(LED::LED_GPIO_CONTINOUS_SCANNING, true);
		std::this_thread::sleep_for(std::chrono::milliseconds(1000));

		std::cout << "BUZZER ON" << std::endl;
		gpioClientPtr->setLed(LED::BUZZER, true);
		std::this_thread::sleep_for(std::chrono::milliseconds(1000));

		std::cout << "BUZZER OFF" << std::endl;
		gpioClientPtr->setLed(LED::BUZZER, false);
		std::this_thread::sleep_for(std::chrono::milliseconds(1000));

		std::cout << "LED_GPIO_STOP_SCAN OFF" << std::endl;
		gpioClientPtr->setLed(LED::LED_GPIO_STOP_SCAN, false);
		std::this_thread::sleep_for(std::chrono::milliseconds(1000));
		std::cout << "LED_GPIO_COPY_DATA OFF" << std::endl;
		gpioClientPtr->setLed(LED::LED_GPIO_COPY_DATA, false);
		std::this_thread::sleep_for(std::chrono::milliseconds(1000));
		std::cout << "LED_GPIO_CONTINOUS_SCANNING OFF" << std::endl;
		gpioClientPtr->setLed(LED::LED_GPIO_CONTINOUS_SCANNING, false);
		std::this_thread::sleep_for(std::chrono::milliseconds(1000));
	}

	return 0;
}
catch(const std::exception& e)
{
	std::cerr << e.what() << std::endl;
	return 1;
}
