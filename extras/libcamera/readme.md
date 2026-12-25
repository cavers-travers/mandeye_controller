# Mandeye Controller Libcamera driver

This project provides a web-based interface for controlling and monitoring a camera using libcamera. The interface allows you to view the camera stream, download full-resolution images, view and edit camera configuration, and inspect photo metadata in real time.

## Features

- **Live Camera Stream:**
  - The main page displays a live stream from the camera.
- **Photo Metadata:**
  - Photo metadata (from `/photoMeta`) is automatically displayed and updated below the camera image.
  - You can also manually refresh the metadata using the "Show Photo Metadata" button.
- **Download Full Image:**
  - Download the latest full-resolution image via the "Download Full Image" button (calls `/photoFull`).
- **Camera Configuration:**
  - View and edit camera configuration in JSON format.
  - Use the "Get Config" and "Set Config" buttons to retrieve and update configuration via `/getConfig` and `/setConfig` endpoints.
- **Stream Control:**
  - Start and stop the live stream using the provided buttons.
## Prerequisites
```aiignore
sudo apt install libcamera-dev libpistache-dev libopencv-dev
```

Add device overlay to /boot/firmware/config.txt:
```aiignore
camera_auto_detect=0
dtoverlay=imx519,cam0
```

Next test cameras:
```aiignore
pi@lineassistpro:~ $ rpicam-still --list-cameras
Available cameras
-----------------
0 : imx519 [4656x3496 10-bit RGGB] (/base/axi/pcie@120000/rp1/i2c@88000/imx519@1a)
    Modes: 'SRGGB10_CSI2P' : 1280x720 [80.01 fps - (1048, 1042)/2560x1440 crop]
                             1920x1080 [60.05 fps - (408, 674)/3840x2160 crop]
                             2328x1748 [30.00 fps - (0, 0)/4656x3496 crop]
                             3840x2160 [18.00 fps - (408, 672)/3840x2160 crop]
                             4656x3496 [9.00 fps - (0, 0)/4656x3496 crop]

```
## Build Instructions
```
cd mandeye_controller/extras/libcamera
mkdir build
cd build
cmake ..
make
sudo make install
```

## Start service
```
sudo systemctl enable mandeye_libcamera_cam0.service 
sudo systemctl start mandeye_libcamera_cam0.service 
    
``` 

## Photos during continuous scanning

While the controller is in continuous scanning, each frame the camera delivers is saved to
`CAMERA_<n>` inside the scan directory as `<prefix><timestamp>.jpg` with its metadata in
`<prefix><timestamp>.meta.json`. The timestamp is Unix time in nanoseconds, the same clock as the
`timestampUnix` column of the lidar IMU files.

- How often: `rateMs` in the camera config file (`/media/usb/cam0_config.json`, created with the
  defaults on first start). A frame is taken once at least `rateMs` ms have passed since the last
  one, so with the default 500 ms and a 30 fps camera the photos come every 533 ms. A frame that
  arrives while the previous one is still being written is skipped.
- USB (UVC) cameras that send MJPEG: the frame is written as the camera sent it, without decoding
  and encoding it again. If the camera leaves out the Huffman tables, the standard tables are
  inserted so the file opens in any viewer. Image quality is then set by the camera.
- Other formats (CSI cameras): the frame is encoded to JPEG before it is written.

## Photo of a stop scan

Each stop scan gets one photo per camera, because the scanner stands still. It is taken when the
lidars start recording, after the 5 s wait, whatever `CAMERA INTERVAL` is. It is saved to
`CAMERA_<n>` inside the stop scan directory, next to the `lidarNNNN.laz` files, under the same kind
of name. Its timestamp lies within the time of its scan (`timestampUnix` in `imuNNNN.csv`), and the
photos sorted by name are in the order of the scans. If a photo cannot be saved, another frame is
tried every 0.5 s until the scan ends.

## Endpoints

- `/photo` - Returns the current camera image (used for live stream).
- `/photoFull` - Returns the latest full-resolution image for download.
- `/photoMeta` - Returns JSON metadata for the current photo.
- `/getConfig` - Returns the current camera configuration as JSON.
- `/setConfig` - Accepts a JSON payload to update the camera configuration.

## Usage

1. Build and run the server (see your main project documentation for details).
2. Open the web interface in your browser (typically served on port 8004).
3. Use the controls on the right to interact with the camera:
    - View the live stream and metadata.
    - Download the full image.
    - View and edit configuration.
    - Start/stop the stream as needed.
   
![img.png](docs/img.png)
## File Overview

- `index.html.h` - Contains the embedded HTML, CSS, and JavaScript for the web UI.
- `LibCameraWrapper.cpp/.h` - Camera control logic (not detailed here).
- `main.cpp` - Main server logic (not detailed here).
- `CMakeLists.txt` - Build configuration.

## Notes

- The web UI is responsive and should work in modern browsers.
- The metadata and image are always in sync, as metadata is fetched with each image update.
- For development, you may need to adjust API endpoint URLs or ports as appropriate.

---




