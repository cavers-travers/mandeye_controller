#!/bin/sh
# Helpers for Mandeye systemd services. An existing login can source this file
# again after upgrading from the package that defined these aliases.
unalias mandeye_start mandeye_stop mandeye_status mandeye_log GPIO_BUZZER_ON GPIO_BUZZER_OFF 2>/dev/null || true
mandeye_controller_unit() {
    if [ -r /etc/mandeye/controller-unit ]; then
        cat /etc/mandeye/controller-unit
    else
        printf '%s\n' mandeye_controller.service
    fi
}
mandeye_start() { sudo systemctl start -- "$(mandeye_controller_unit)"; }
mandeye_stop() { sudo systemctl stop -- "$(mandeye_controller_unit)"; }
mandeye_status() { sudo systemctl status -- "$(mandeye_controller_unit)"; }
mandeye_log() { journalctl -u "$(mandeye_controller_unit)"; }
alias mandeye_fakepps_start="sudo systemctl start mandeye_fake_pps.service"
alias mandeye_fakepps_stop="sudo systemctl stop mandeye_fake_pps.service"
alias mandeye_fakepps_status="sudo systemctl status mandeye_fake_pps.service"
alias mandeye_fakepps_log="journalctl -u mandeye_fake_pps.service"
alias mandeye_slavepps_start="sudo systemctl start mandeye_slave_pps.service"
alias mandeye_slavepps_stop="sudo systemctl stop mandeye_slave_pps.service"
alias mandeye_slavepps_status="sudo systemctl status mandeye_slave_pps.service"
alias mandeye_slavepps_log="journalctl -u mandeye_slave_pps.service"
alias mandeye_test="curl 127.0.0.1:8003/json/status --silent"
alias mandeye_gnss_satellites="mandeye_test | grep satellites_tracked"

alias mandeye_cam0_status="sudo systemctl status mandeye_libcamera_cam0.service"
alias mandeye_cam1_status="sudo systemctl status mandeye_libcamera_cam1.service"
alias mandeye_cam0_stop="sudo systemctl stop mandeye_libcamera_cam0.service"
alias mandeye_cam1_stop="sudo systemctl stop mandeye_libcamera_cam1.service"
alias mandeye_cam0_start="sudo systemctl start mandeye_libcamera_cam0.service"
alias mandeye_cam1_start="sudo systemctl start mandeye_libcamera_cam1.service"
alias mandeye_cam0_log="journalctl -u mandeye_libcamera_cam0.service"
alias mandeye_cam1_log="journalctl -u mandeye_libcamera_cam1.service"

alias mandeye_phc2sys_status="sudo systemctl status mandeye_phc2sys-gm-eth0.service"
alias mandeye_phc2sys_start="sudo systemctl start mandeye_phc2sys-gm-eth0.service"
alias mandeye_phc2sys_stop="sudo systemctl stop mandeye_phc2sys-gm-eth0.service"
alias mandeye_phc2sys_log="journalctl -u mandeye_phc2sys-gm-eth0.service"
alias mandeye_ptp4l_status="sudo systemctl status mandeye_ptp4l-gm-eth0.service"
alias mandeye_ptp4l_grandmaster_start="sudo systemctl start mandeye_ptp4l-gm-eth0.service"
alias mandeye_ptp4l_grandmaster_stop="sudo systemctl stop mandeye_ptp4l-gm-eth0.service"
alias mandeye_ptp4l_grandmaster_log="journalctl -u mandeye_ptp4l-gm-eth0.service"

alias mandeye_extra_gnss_status="sudo systemctl status mandeye_extra_gnss.service"
alias mandeye_extra_gnss_start="sudo systemctl start mandeye_extra_gnss.service"
alias mandeye_extra_gnss_stop="sudo systemctl stop mandeye_extra_gnss.service"
alias mandeye_extra_gnss_log="journalctl -u mandeye_extra_gnss.service"

alias mandeye_oled_status="sudo systemctl status mandeye_oled_status.service"
alias mandeye_oled_start="sudo systemctl start mandeye_oled_status.service"
alias mandeye_oled_stop="sudo systemctl stop mandeye_oled_status.service"
alias mandeye_oled_log="journalctl -u mandeye_oled_status.service"

alias mandeye_murata_uart_imu_status="sudo systemctl status mandeye_murata_uart_driver.service"
alias mandeye_murata_uart_imu_start="sudo systemctl start mandeye_murata_uart_driver.service"
alias mandeye_murata_uart_imu_stop="sudo systemctl stop mandeye_murata_uart_driver.service"
alias mandeye_murata_uart_imu_log="journalctl -u mandeye_murata_uart_driver.service"

alias mandeye_services_status="bash /opt/mandeye/check_services.sh"
