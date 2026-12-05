cmake_minimum_required(VERSION 3.0.0)
set(CMAKE_CXX_STANDARD 17)

project (mandeye_multisensor)

set (MANDEYE_VERSION "0.83")
message(STATUS "Mandeye version is : ${MANDEYE_VERSION}")

set(SYSTEM_ARCH "${CMAKE_SYSTEM_PROCESSOR}")
message("pistache")

# pistache
find_package(PkgConfig)
pkg_check_modules(Pistache REQUIRED IMPORTED_TARGET libpistache)

message("LASzip library")
# LASzip library
add_subdirectory(3rd/LASzip)
include_directories(3rd/LASzip/include)

message("INCBIN")
# INCBIN
include_directories(3rd/incbin)

# Tracy profiler — headers always available (macros are no-ops without TRACY_ENABLE)
include_directories(3rd/tracy/public)
set(MANDEYE_USE_TRACY OFF CACHE BOOL "Enable Tracy profiler")
if(MANDEYE_USE_TRACY)
    message(STATUS "Tracy profiler enabled")
    option(TRACY_ENABLE "" ON)
    option(TRACY_ON_DEMAND "" ON)
    add_subdirectory(3rd/tracy)
    set_property(TARGET TracyClient PROPERTY POSITION_INDEPENDENT_CODE ON)
else()
    message(STATUS "Tracy profiler disabled")
endif()


include_directories(code/)

set(MANDEYE_USE_OUSTER_SDK OFF CACHE BOOL  "Use Ouster SDK ")
set(MANDEYE_USE_LIVOX_SDK2 ON CACHE BOOL "Use Livox SDK (HAP/Mid360)")
set(MANDEYE_USE_SICK OFF CACHE BOOL "Use SICK SCAN XD SDK (Multiscan MRS1000), requires SICK SDK to be installed")
set(MANDEYE_USE_HESAI_SDK2 OFF CACHE BOOL "Use Hesai SDK2 (PandarXT/GT)")

# NMEA and libserial
find_path(LIBSERIAL_INCLUDE_DIR SerialPort.h
        PATH_SUFFIXES include
        PATHS /usr /usr/local /usr/include/libserial)
message(${LIBSERIAL_INCLUDE_DIR})
find_library(LIBSERIAL_LIBRARY
        NAMES libserial.so
        PATH_SUFFIXES lib
        PATHS /usr/lib)
include_directories(3rd/minmea ${LIBSERIAL_INCLUDE_DIR})
add_library(minea STATIC 3rd/minmea/minmea.c)

# GPIOD

find_library(GPIOD_LIBRARY NAMES libgpiod.so)
if(NOT GPIOD_LIBRARY)
    message(FATAL_ERROR "gpiod library not found. Install apt install libgpiod-dev")
endif()

# get git info
execute_process(
        COMMAND git rev-parse HEAD
        WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
        OUTPUT_VARIABLE GIT_HASH
        OUTPUT_STRIP_TRAILING_WHITESPACE
)

# Generate the header file
configure_file(
        ${CMAKE_SOURCE_DIR}/code/compilation_constants.h.in
        ${CMAKE_BINARY_DIR}/compilation_constants.h
        @ONLY
)
# Include the generated file in the project
include_directories(${CMAKE_BINARY_DIR})
#executable
set(LIDAR_SOURCES
    code/lidars/dummy/ButterLidar.cpp
    code/lidars/LidarImplementation.cpp
)
set(LIDAR_LIBRARIES )

if (${MANDEYE_USE_OUSTER_SDK})
    # We need to separate the Ouster SDK from the main project to avoid conflicts with SPDLOG in LIVOX SDK2
    message("Ouster SDK")
    add_subdirectory(3rd/ouster-sdk)
    add_executable(ouster_client_example code/lidars/ouster/ouster_client_example.cpp)
    target_link_libraries(ouster_client_example PRIVATE OusterSDK::ouster_client)

    # Create isolated static library for Ouster integration
    add_library(ouster_lib
        code/lidars/ouster/OusterClient.cpp
    )
    target_link_libraries(ouster_lib PRIVATE OusterSDK::ouster_client)
    target_include_directories(ouster_lib PRIVATE 3rd/ouster-sdk/ouster_client/include)

    list(APPEND LIDAR_LIBRARIES ouster_lib)
    install(TARGETS ouster_lib LIBRARY DESTINATION /opt/mandeye/)
    add_compile_definitions(MANDEYE_USE_OUSTER_SDK)
endif ()

if (${MANDEYE_USE_LIVOX_SDK2})
    message("Livox SDK2")
    # Livox SDK2

    add_subdirectory(3rd/Livox-SDK2)
    add_library(livox2_lib SHARED
            code/lidars/livoxsdk2/LivoxClient.cpp
    )
    target_link_libraries(livox2_lib PRIVATE livox_lidar_sdk_shared)
    target_include_directories(livox2_lib PRIVATE 3rd/Livox-SDK2/include)
    install(TARGETS livox2_lib LIBRARY DESTINATION /opt/mandeye/)
    list(APPEND LIDAR_LIBRARIES livox2_lib)
    # add defines
    add_compile_definitions(MANDEYE_USE_LIVOX_SDK2)
endif()


if (${MANDEYE_USE_SICK})
    message("SICK SDK")
    # SICK SDK
    find_package(sick_scan_xd REQUIRED)
    if (TARGET sick_scan_xd::sick_scan_xd_shared_lib)
        add_executable(sick_client_example code/lidars/sick/sick_client_example.cpp)
        target_link_libraries(sick_client_example PRIVATE sick_scan_xd::sick_scan_xd_shared_lib )

        add_library(sick_lib
            code/lidars/sick/SickClient.cpp
        )
        target_link_libraries(sick_lib PRIVATE sick_scan_xd::sick_scan_xd_shared_lib)
        install(TARGETS sick_lib LIBRARY DESTINATION /opt/mandeye/)
        list(APPEND LIDAR_LIBRARIES sick_lib)
        add_compile_definitions(MANDEYE_USE_SICK)
    else()
        message(FATAL_ERROR "SICK SDK not found. Install SICK SDK to use this feature.")
    endif()
endif()

if (${MANDEYE_USE_HESAI_SDK2})
    message("Hesai SDK2")
    add_subdirectory(3rd/hesai_sdk)
    add_library(hesai_lib SHARED
            code/lidars/hesai/HesaiClient.cpp
    )
    target_link_libraries(hesai_lib PRIVATE hesai_sdk_lib)
    target_include_directories(hesai_lib PRIVATE 3rd/hesai_sdk/driver 3rd/hesai_sdk/libhesai 3rd/hesai_sdk)
    install(TARGETS hesai_lib LIBRARY DESTINATION /opt/mandeye/)
    list(APPEND LIDAR_LIBRARIES hesai_lib)
    add_compile_definitions(MANDEYE_USE_HESAI_SDK2)
endif()

add_library(mandeye_device_config STATIC code/hardware_config/device_config.cpp)

add_executable(control_program code/main.cpp code/gnss.cpp code/web_page.h
        ${LIDAR_SOURCES}
        ${LIDAR_SOURCES}
        code/gpios.cpp code/FileSystemClient.cpp code/save_laz.cpp code/save_data.cpp
        code/utils/TimeStampReceiver.cpp code/publisher.cpp)

set(CMAKE_CXX_LINK_FLAGS "${CMAKE_CXX_LINK_FLAGS} -latomic " )


target_link_libraries(control_program mandeye_device_config pthread ${LIDAR_LIBRARIES} pistache atomic laszip ${LIBSERIAL_LIBRARY} minea gpiod zmq)

if(MANDEYE_USE_TRACY)
    target_link_libraries(control_program TracyClient)
    target_compile_definitions(control_program PRIVATE TRACY_ENABLE)
endif()

set_target_properties(control_program PROPERTIES
        INSTALL_RPATH "/opt/mandeye;/opt/mandeye/lib"
        BUILD_WITH_INSTALL_RPATH TRUE
)

add_executable(led_demo code/led_demo.cpp code/gpios.cpp)
set(CMAKE_CXX_LINK_FLAGS "${CMAKE_CXX_LINK_FLAGS}")
target_link_libraries(led_demo mandeye_device_config gpiod pthread)


add_executable(button_demo code/button_demo.cpp code/gpios.cpp)
set(CMAKE_CXX_LINK_FLAGS "${CMAKE_CXX_LINK_FLAGS}")
target_link_libraries(button_demo mandeye_device_config gpiod pthread)

# Define install directories
install(TARGETS control_program led_demo button_demo
        RUNTIME DESTINATION /opt/mandeye/)

set(MANDEYE_USE_LIBCAMERA ON CACHE BOOL "Build libcamera extra")

add_subdirectory(extras/utils)
if(MANDEYE_USE_LIBCAMERA)
    add_subdirectory(extras/libcamera)
endif()
add_subdirectory(extras/rtkNmea)
set(MANDEYE_BUILD_EXTRAS_MURATA_UART_IMU ON CACHE BOOL "Build Murata UART IMU extra module - Experimental")
if (MANDEYE_BUILD_EXTRAS_MURATA_UART_IMU)
    message(STATUS "Building Murata SPI IMU extra module")
    add_subdirectory(extras/MurataUartImu)
endif()

add_subdirectory(extras/FakePPS)
add_subdirectory(extras/SlavePPS)
add_subdirectory(extras/oled_status)

option(MANDEYE_STRICT_BUILD "Enable CI compiler warnings and Clang static analysis" OFF)
if(MANDEYE_STRICT_BUILD)
    set(mandeye_warnings -Wall -Wextra -Werror=array-bounds -Werror=return-type -Werror=format -Werror=format=2)
    if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        list(APPEND mandeye_warnings -Werror=address)
    elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        list(APPEND mandeye_warnings -Werror=pointer-bool-conversion)
        find_program(MANDEYE_CLANG_TIDY clang-tidy)
        if(NOT MANDEYE_CLANG_TIDY)
            message(FATAL_ERROR "MANDEYE_STRICT_BUILD with Clang requires clang-tidy")
        endif()
        if(TARGET livox_lidar_sdk_static)
            # Keep diagnostics from the vendored SDK visible without its blanket -Werror.
            target_compile_options(livox_lidar_sdk_static PRIVATE -Wno-error)
            target_compile_options(livox_lidar_sdk_shared PRIVATE -Wno-error)
        endif()
    endif()

    foreach(target IN ITEMS control_program led_demo button_demo
            livox2_lib ouster_lib ouster_client_example sick_lib sick_client_example hesai_lib
            mandeye_extra_utils mandeye_libcamera mandeye_extra_gnss mandeye_murata_uart_driver
            mandeye_fake_pps slave_pps oled_status)
        if(TARGET ${target})
            target_compile_options(${target} PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:${mandeye_warnings}>")
            if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
                set_target_properties(${target} PROPERTIES CXX_CLANG_TIDY "${MANDEYE_CLANG_TIDY}")
            endif()
        endif()
    endforeach()
endif()

install(PROGRAMS packing/mandeye-activate DESTINATION /usr/sbin)
install(PROGRAMS packing/vendor-selected packing/mandeye-storage DESTINATION /usr/lib/mandeye)
install(PROGRAMS packing/mandeye-storage-generator DESTINATION /usr/lib/systemd/system-generators)
install(FILES extras/picamera2/camera.py DESTINATION /opt/mandeye/extras/picamera2)
install(FILES extras/picamera2/services/mandeye_picamera.service DESTINATION /usr/lib/systemd/system)
install(FILES packing/services/10-mandeye-selection.conf packing/services/20-mandeye-storage.conf
        DESTINATION /usr/lib/systemd/system/mandeye_controller.service.d)
install(DIRECTORY packing/examples/ DESTINATION /usr/share/mandeye/examples FILES_MATCHING PATTERN "*.json")
install(FILES packing/helpers.sh DESTINATION /opt/mandeye/)
install(FILES packing/services/mandeye_controller.service  DESTINATION /usr/lib/systemd/system)

install(FILES packing/services/mandeye_phc2sys-gm-eth0.service DESTINATION /usr/lib/systemd/system)
install(FILES packing/services/mandeye_ptp4l-gm-eth0.service DESTINATION /usr/lib/systemd/system)
install(FILES packing/config/gm-udp.conf DESTINATION /opt/mandeye/)
install(FILES packing/check_services.sh DESTINATION /opt/mandeye/)
# Packaging
set(CPACK_GENERATOR "DEB")
set(CPACK_PACKAGE_NAME "mandeye-multisensor")
execute_process(COMMAND git show -s --format=%ct HEAD WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
        OUTPUT_VARIABLE COMMIT_TIME OUTPUT_STRIP_TRAILING_WHITESPACE)
string(SUBSTRING "${GIT_HASH}" 0 12 PACKAGE_HASH)
set(CPACK_PACKAGE_VERSION "${MANDEYE_VERSION}+git${COMMIT_TIME}.${PACKAGE_HASH}")
set(CPACK_PACKAGE_CONTACT "Michał Pełka <michalpelka@gmail.com>")
set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
set(CPACK_DEBIAN_PACKAGE_DEPENDS "systemd, dbus | dbus-system-bus, python3, util-linux")
set(CPACK_DEBIAN_PACKAGE_RECOMMENDS "linuxptp")
set(CPACK_DEBIAN_PACKAGE_CONTROL_EXTRA
        "${CMAKE_CURRENT_SOURCE_DIR}/packing/postinst/preinst"
        "${CMAKE_CURRENT_SOURCE_DIR}/packing/postinst/postinst"
        "${CMAKE_CURRENT_SOURCE_DIR}/packing/postinst/postrm")
include(CPack)
