#pragma once
#include <cerrno>
#include <fcntl.h>
#include <initializer_list>
#include <linux/i2c-dev.h>
#include <linux/i2c.h>
#include <string>
#include <sys/ioctl.h>
#include <unistd.h>

namespace mandeye::extras
{
//! Whether a device answers at address on /dev/i2c-<bus>, checked the way i2cdetect does
//! (an SMBus quick write, which a display ignores).
inline bool i2cDeviceAnswers(int bus, int address)
{
	const std::string path = "/dev/i2c-" + std::to_string(bus);
	const int fd = open(path.c_str(), O_RDWR);
	if(fd < 0)
		return false;
	bool answers = false;
	if(ioctl(fd, I2C_SLAVE, address) >= 0)
	{
		i2c_smbus_ioctl_data quick{};
		quick.read_write = I2C_SMBUS_WRITE;
		quick.command = 0;
		quick.size = I2C_SMBUS_QUICK;
		quick.data = nullptr;
		answers = ioctl(fd, I2C_SMBUS, &quick) >= 0;
	}
	else if(errno == EBUSY)
	{
		answers = true; // a kernel driver holds the address, so the device is there
	}
	close(fd);
	return answers;
}

//! SSD1306 displays sit at 0x3C, some modules at 0x3D. Returns the address found, 0 when none answers.
inline int findOledAddress(int bus = 1)
{
	for(const int address : {0x3C, 0x3D})
		if(i2cDeviceAnswers(bus, address))
			return address;
	return 0;
}
} // namespace mandeye::extras
