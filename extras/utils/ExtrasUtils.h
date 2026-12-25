#pragma once
#include <functional>
#include <nlohmann/json.hpp>
#include <string>
namespace mandeye::extras
{

namespace keys
{
constexpr const char* ZMQ_ENDPOINT = "tcp://localhost:5556";
constexpr const char* MODE = "mode";
constexpr const char* CONTINUOUS_SCAN_DIRECTORY = "continousScanDirectory";
constexpr const char* TIME = "time";
constexpr const char* STOP_SCAN_DIRECTORY = "stopScanDirectory";
constexpr const char* DECIMATION = "decimation";
constexpr const char* POINTS = "points";
constexpr const char* ERROR_REASON = "errorReason";
constexpr const char* NEXT_ERROR_REASON = "nextErrorReason"; // a second error waiting behind the shown one
constexpr const char* WARNINGS = "warnings";
constexpr const char* MIN_FREE_MB = "minFreeMb";
constexpr const char* SCREEN = "screen"; // lines replacing the OLED status: settings menu, questions
constexpr const char* SETTINGS = "settings"; // summary of MANDEYE_CONFIG.txt, e.g. "10s DEC1 CAM0.5 L2"
constexpr const char* SETTINGS_MENU = "settingsMenu"; // pressing both buttons opens the settings menu
constexpr const char* CAMERA_INTERVAL_MS = "cameraIntervalMs"; // time between photos
constexpr const char* MODE_SCANNING = "SCANNING";
constexpr const char* MODE_STOPPING = "STOPPING";
constexpr const char* MODE_STOP_SCAN = "STOP_SCAN_IN_PROGRESS"; // the lidars record, after the 5 s wait for the scanner to stand still
} // namespace keys

//! Returns environment variable value or default
std::string getEnvString(const std::string& env, const std::string& def);

using StatusCallback = std::function<void(const nlohmann::json&)>;

//! Connects a ZeroMQ SUB socket to ZMQ_ENDPOINT and calls callback with the raw message string.
//! Blocks forever; aborts on ZMQ error.
void startZeroMQListener(const StatusCallback& callback);

} // namespace mandeye::extras