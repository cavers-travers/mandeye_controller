cmake_minimum_required(VERSION 3.13)
project(libcamera_jpeg_example)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(PkgConfig REQUIRED)
pkg_check_modules(LIBCAMERA REQUIRED libcamera)

find_package( OpenCV REQUIRED )
include_directories( ${OpenCV_INCLUDE_DIRS} )

include_directories(${LIBCAMERA_INCLUDE_DIRS} ${LIBJPEG_INCLUDE_DIRS})

find_package(PkgConfig)
pkg_check_modules(Pistache REQUIRED IMPORTED_TARGET libpistache)

pkg_check_modules(ZMQ REQUIRED libzmq)

add_executable(mandeye_libcamera main.cpp LibCameraWrapper.cpp LibCameraWrapper.h MjpegFrame.cpp MjpegFrame.h)
target_link_libraries(mandeye_libcamera PkgConfig::Pistache ${LIBCAMERA_LIBRARIES} ${OpenCV_LIBS} mandeye_extra_utils)

install(TARGETS mandeye_libcamera
        RUNTIME DESTINATION /opt/mandeye/extras/)

install(FILES services/mandeye_libcamera_cam0.service  DESTINATION /usr/lib/systemd/system)
install(FILES services/mandeye_libcamera_cam1.service  DESTINATION /usr/lib/systemd/system)
