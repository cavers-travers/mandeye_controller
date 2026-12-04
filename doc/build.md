# Build the field package

On 64-bit Raspberry Pi OS Bookworm, use the Raspberry Pi camera libraries from the distribution archive. Check out the commit you want to test, including submodules.

```bash
git clone --recurse-submodules https://github.com/dlubom/mandeye_controller.git
cd mandeye_controller
git fetch origin pull/5/head
git switch --detach FETCH_HEAD
git submodule update --init --recursive
sudo apt update
sudo apt install build-essential cmake file git pkg-config libserial-dev libgpiod-dev \
  libzmq3-dev libboost-all-dev libpistache-dev rapidjson-dev nlohmann-json3-dev \
  cppzmq-dev libcamera-dev libopencv-dev pps-tools
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DMANDEYE_USE_LIBCAMERA=ON
cmake --build build --parallel 1
cpack --config build/CPackConfig.cmake -G DEB -B build/deb
```

Choose more build workers on a Pi with sufficient memory. All four wiring examples ship with this binary. The Actions build runs on native ARM64 in a Bookworm container with the Raspberry Pi camera archive configured. It tests the installed package before publishing the raw file. For optional SDK build switches, see [CMakeLists.txt](../CMakeLists.txt). [Field installation and first scan](../README.md) · [Packaging workflow](../.github/workflows/build-deb.yml)
