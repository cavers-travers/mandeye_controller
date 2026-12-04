#include <ctime>
#include <fcntl.h>
#include <iostream>
#include <minmea.h>
#include <optional>
#include <string>
#include <sys/time.h>
#include <sys/timepps.h>
#include <termios.h>
#include <unistd.h>
#include <unordered_map>

#include "hardware_config/device_config.h"

static void setup_uart(int fd, speed_t baud)
{
	struct termios tty
	{ };
	if(tcgetattr(fd, &tty) != 0)
	{
		perror("tcgetattr");
		return;
	}
	cfsetispeed(&tty, baud);
	cfsetospeed(&tty, baud);
	tty.c_cflag |= (CLOCAL | CREAD);
	tty.c_cflag &= ~CSIZE;
	tty.c_cflag |= CS8;
	tty.c_cflag &= ~PARENB;
	tty.c_cflag &= ~CSTOPB;
	tty.c_cflag &= ~CRTSCTS;
	tty.c_lflag = 0;
	tty.c_iflag = 0;
	tty.c_oflag = 0;
	tty.c_cc[VMIN] = 1;
	tty.c_cc[VTIME] = 0;
	tcsetattr(fd, TCSANOW, &tty);
}

int main(int argc, char** argv)
try
{
	const bool validate = argc >= 2 && std::string(argv[1]) == "--validate-config";
	if(argc > 3 || (argc > 1 && !validate))
		throw std::runtime_error("Usage: slave_pps [--validate-config [PATH]]");
	const auto device = hardware::readDeviceConfig(argc == 3 ? argv[2] : hardware::DeviceConfigPath);
	const auto input = hardware::effectiveSlavePps(device);
	if(!input)
		throw std::runtime_error(device.path + ": /slave_pps: configure a PPS device and NMEA input before starting SlavePPS");
	const auto& uartPort = input->serial.uart;
	const auto& ppsDevice = input->device;
	const auto baudInt = input->serial.baud;
	if(validate)
	{
		std::cout << nlohmann::json{{"uart", uartPort}, {"baud", baudInt}, {"device", ppsDevice}}.dump() << std::endl;
		return 0;
	}

	int uart = open(uartPort.c_str(), O_RDONLY | O_NOCTTY);
	if(uart < 0)
	{
		perror("UART open");
		return 1;
	}
	setup_uart(uart, hardware::serialSpeed(baudInt));
	FILE* gps = fdopen(uart, "r");

	int ppsfd = open(ppsDevice.c_str(), O_RDONLY);
	if(ppsfd < 0)
	{
		perror("PPS open");
		return 1;
	}

	pps_handle_t pps;
	time_pps_create(ppsfd, &pps);
	pps_params_t params;
	time_pps_getparams(pps, &params);
	params.mode |= PPS_CAPTUREASSERT;
	time_pps_setparams(pps, &params);

	std::cout << "GPS+PPS sync started" << " uart=" << uartPort << " baud=" << baudInt << " pps=" << ppsDevice << std::endl;

	char buf[256];
	while(true)
	{
		if(!fgets(buf, sizeof(buf), gps))
			continue;

		if(minmea_sentence_id(buf, false) != MINMEA_SENTENCE_RMC)
			continue;

		struct minmea_sentence_rmc rmc
		{ };
		if(!minmea_parse_rmc(&rmc, buf) || !rmc.valid)
			continue;

		// Only sync on whole seconds
		if(rmc.time.microseconds != 0)
			continue;

		std::cout << "RMC: " << buf;

		struct tm tm
		{ };
		tm.tm_hour = rmc.time.hours;
		tm.tm_min = rmc.time.minutes;
		tm.tm_sec = rmc.time.seconds;
		tm.tm_mday = rmc.date.day;
		tm.tm_mon = rmc.date.month - 1;
		tm.tm_year = rmc.date.year + 100;

		const time_t gps_time = timegm(&tm);
		std::cout << "GPS second: " << gps_time << std::endl;

		pps_info_t info;
		if(time_pps_fetch(pps, PPS_TSFMT_TSPEC, &info, nullptr) < 0)
		{
			perror("pps_fetch");
			continue;
		}

		// Set clock to the next whole second (aligned with next PPS pulse)
		timespec ts{};
		ts.tv_sec = gps_time + 1;
		ts.tv_nsec = 0;

		if(clock_settime(CLOCK_REALTIME, &ts) < 0)
			perror("clock_settime");
		else
			std::cout << "Time set to " << ts.tv_sec << std::endl;
	}
}
catch(const std::exception& e)
{
	std::cerr << e.what() << std::endl;
	return 1;
}
