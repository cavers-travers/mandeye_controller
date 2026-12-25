#include <iomanip>
#include <iostream>
#include <memory>
#include <thread>

#include <fstream>
#include <libcamera/libcamera.h>
#include <pistache/endpoint.h>
#include <zmq.hpp>

using namespace libcamera;
using namespace std::chrono_literals;
#include "../utils/ExtrasUtils.h"
#include "LibCameraWrapper.h"
#include "index.html.h"
#include <chrono>
#include <fcntl.h>
#include <fstream>
#include <future>
#include <opencv2/opencv.hpp>
#include <sys/mman.h>
#include <unistd.h>

using namespace Pistache;

namespace global
{
mandeye::LibCameraWrapper cam;
cv::Mat lastPhoto; // empty for an MJPEG camera, which fills lastJpeg instead
std::vector<uchar> lastJpeg;
nlohmann::json photoMetadata;
std::mutex photoMutex;
nlohmann::json loadedUSBConfig;
std::mutex stateMutex;
std::string state;
std::string continousScanTarget;
std::string stopScanTarget;
std::atomic<bool> stopScanPhotoPending{false}; // the running stop scan has no photo yet
int cameraNo = 0;
std::string prefix = "cam0_";
std::string configFileName = "/media/usb/cam0_config.json";
bool isContinousScanRunning()
{
	std::lock_guard<std::mutex> lck(global::stateMutex);
	return global::state == mandeye::extras::keys::MODE_SCANNING;
}
std::string getContinousScanTarget()
{
	std::lock_guard<std::mutex> lck(global::stateMutex);
	return global::continousScanTarget;
}
bool isStopScanRunning()
{
	std::lock_guard<std::mutex> lck(global::stateMutex);
	return global::state == mandeye::extras::keys::MODE_STOP_SCAN;
}
std::string getStopScanTarget()
{
	std::lock_guard<std::mutex> lck(global::stateMutex);
	return global::stopScanTarget;
}

//! Call with photoMutex held.
bool hasPhoto()
{
	return !global::lastPhoto.empty() || !global::lastJpeg.empty();
}

//! The last frame, decoded if the camera sent it as JPEG.
cv::Mat lastPhotoDecoded()
{
	std::vector<uchar> jpeg;
	{
		std::lock_guard<std::mutex> lck(global::photoMutex);
		if(global::lastJpeg.empty())
			return global::lastPhoto.clone();
		jpeg = global::lastJpeg;
	}
	return cv::imdecode(jpeg, cv::IMREAD_COLOR);
}

} // namespace global

template <typename T>
std::optional<T> GetValue(const Http::Request& request, const std::string& key)
{
	auto query = request.query();
	if(query.has(key))
	{
		try
		{
			return std::stof(query.get(key).value());
		}
		catch(const std::exception& e)
		{
			std::cerr << "Error parsing query parameter " << key << ": " << e.what() << std::endl;
			return std::nullopt;
		}
	}
	return std::nullopt;
}

struct HelloHandler : public Http::Handler
{
	HTTP_PROTOTYPE(HelloHandler)

	void onRequest(const Http::Request& request, Http::ResponseWriter writer) override
	{
		auto setCors = [&](Http::ResponseWriter& w) {
			w.headers().add<Http::Header::AccessControlAllowOrigin>("*");
			w.headers().add<Http::Header::AccessControlAllowMethods>("GET,POST,OPTIONS");
			w.headers().add<Http::Header::AccessControlAllowHeaders>("Content-Type");
		};

		setCors(writer);
		if(request.resource() == "/photo")
		{
			const cv::Mat photo = global::lastPhotoDecoded();
			if(photo.empty())
			{
				writer.send(Http::Code::Not_Found, "No photo yet");
				return;
			}
			cv::Mat img;
			// scale down
			cv::resize(photo, img, cv::Size(640, 480));
			std::vector<uchar> buf;
			cv::imencode(".jpg", img, buf);
			Http::Response response;
			writer.send(Http::Code::Ok, std::string(buf.begin(), buf.end()));
			return;
		}
		if(request.resource() == "/photoMeta")
		{
			std::lock_guard<std::mutex> lck(global::photoMutex);
			if(!global::hasPhoto())
			{
				writer.send(Http::Code::Not_Found, "No photo yet");
				return;
			}
			writer.send(Http::Code::Ok, global::photoMetadata.dump(4), MIME(Application, Json));
			return;
		}
		else if(request.resource() == "/photoFull")
		{
			std::vector<uchar> buf;
			{
				std::lock_guard<std::mutex> lck(global::photoMutex);
				if(!global::hasPhoto())
				{
					writer.send(Http::Code::Not_Found, "No photo yet");
					return;
				}
				if(!global::lastJpeg.empty())
					buf = global::lastJpeg; // full resolution as the camera sent it
				else
					cv::imencode(".jpg", global::lastPhoto, buf);
			}
			Http::Response response;
			writer.send(Http::Code::Ok, std::string(buf.begin(), buf.end()));
		}
		else if(request.resource() == "/getConfig")
		{
			auto config = global::cam.getCameraConfig();
			writer.send(Http::Code::Ok, config.dump(4), MIME(Application, Json));
			return;
		}
		else if(request.resource() == "/setConfig")
		{

			std::cerr << "Req method=" << request.method() << " resource=" << request.resource() << " body.len=" << request.body().size()
					  << std::endl;

			if(request.method() == Http::Method::Post)
			{

				// Preflight: return CORS headers immediately, do NOT parse body
				if(request.method() == Http::Method::Options)
				{
					setCors(writer);
					writer.send(Http::Code::Ok, "OK");
					return;
				}

				if(request.method() != Http::Method::Post)
				{
					setCors(writer);
					writer.send(Http::Code::Method_Not_Allowed, "Use POST");
					return;
				}

				auto body = request.body(); // the raw body (string)
				std::cout << "Body: " << body << std::endl;
				if(body.empty())
				{
					writer.send(Http::Code::Bad_Request, "Empty body");
					return;
				}
				try
				{
					std::cout << "Parsing JSON" << std::endl;
					std::cout << body << std::endl;
					nlohmann::json config = nlohmann::json::parse(body);
					global::cam.stop();
					global::cam.start(global::cameraNo, config, libcamera::StreamRole::StillCapture);
					global::cam.capture();
					writer.send(Http::Code::Ok, "OK");
				}
				catch(const std::exception& e)
				{
					std::cerr << "Error parsing JSON: " << e.what() << std::endl;
					writer.send(Http::Code::Bad_Request, "Invalid JSON");
				}
				return;
			}

			setCors(writer);
			writer.send(Http::Code::Method_Not_Allowed, "Use POST with JSON body");
			return;
		}
		else
		{
			writer.send(Http::Code::Ok, indexWebPageData.data(), MIME(Text, Html));
			return;
		}
	}
};

void clientThread()
{
	mandeye::extras::startZeroMQListener([](const nlohmann::json& j) {
		std::lock_guard<std::mutex> lck(global::stateMutex);
		if(j.contains(mandeye::extras::keys::STOP_SCAN_DIRECTORY))
		{
			global::stopScanTarget = j[mandeye::extras::keys::STOP_SCAN_DIRECTORY].get<std::string>();
		}
		if(j.contains(mandeye::extras::keys::MODE))
		{
			const std::string previous = global::state;
			global::state = j[mandeye::extras::keys::MODE].get<std::string>();
			// The scanner stands still during a stop scan, so one photo shows it all. It is taken as the
			// scan starts: CAMERA INTERVAL can be as long as the scan itself.
			const bool stopScan = global::state == mandeye::extras::keys::MODE_STOP_SCAN;
			if(!stopScan)
			{
				global::stopScanPhotoPending = false;
			}
			else if(previous != global::state)
			{
				global::stopScanPhotoPending = true;
				global::cam.requestFrameNow();
			}
		}
		if(j.contains(mandeye::extras::keys::CONTINUOUS_SCAN_DIRECTORY))
		{
			global::continousScanTarget = j[mandeye::extras::keys::CONTINUOUS_SCAN_DIRECTORY].get<std::string>();
		}
		// CAMERA INTERVAL from MANDEYE_CONFIG.txt, raised by the controller while saving falls behind
		if(j.contains(mandeye::extras::keys::CAMERA_INTERVAL_MS))
		{
			const auto rateMs = j[mandeye::extras::keys::CAMERA_INTERVAL_MS].get<uint32_t>();
			static uint32_t lastRateMs = 0;
			// Set every time: starting the camera reads rateMs from its config file again.
			if(rateMs > 0)
				global::cam.setRateMs(rateMs);
			if(rateMs > 0 && rateMs != lastRateMs)
			{
				lastRateMs = rateMs;
				std::cout << "Photo interval " << rateMs << " ms from the controller" << std::endl;
			}
		}
	});
}

int main(int argc, char** argv)
{
	std::cout << "Starting" << std::endl;

	global::cameraNo = 0;
	int portNo = 8004;
	bool skipConfig = false;

	// Simple CLI parsing: --camera / -c, --port / -p, --config / -f, --help / -h
	for(int i = 1; i < argc; ++i)
	{
		std::string arg = argv[i];
		if((arg == "--camera" || arg == "-c") && i + 1 < argc)
		{
			try
			{
				global::cameraNo = std::stoi(argv[++i]);
			}
			catch(...)
			{ /* ignore on parse error */
			}
		}
		else if((arg == "--port" || arg == "-p") && i + 1 < argc)
		{
			try
			{
				portNo = std::stoi(argv[++i]);
			}
			catch(...)
			{ /* ignore on parse error */
			}
		}
		else if((arg == "--prefix" || arg == "-t") && i + 1 < argc)
		{
			global::prefix = argv[++i];
		}
		else if((arg == "--config" || arg == "-f") && i + 1 < argc)
		{
			global::configFileName = argv[++i];
		}
		else if(arg == "--help" || arg == "-h")
		{
			std::cout << "Usage: " << argv[0] << " [--camera <n>] [--port <n>] [--config <path>]\n";
			std::cout << "       " << argv[0] << " [--skip-config]\n";
			return 0;
		}
	}

	std::cout << "Using cameraNo=" << global::cameraNo << " port=" << portNo << " config=" << global::configFileName << std::endl;
	std::cout << "Loading camera config from " << global::configFileName << std::endl;

	// try to load config

	try
	{
		if(!std::filesystem::exists(global::configFileName))
		{
			throw std::runtime_error("Config file not found on USB, will create default config");
		}
		global::loadedUSBConfig = nlohmann::json::parse(std::ifstream(global::configFileName));
	}
	catch(const std::exception& e)
	{
		std::cerr << "Failed to load config: " << e.what() << std::endl;
	}

	// check if disabled
	if(global::loadedUSBConfig.is_object())
	{
		if(global::loadedUSBConfig.contains("disabled"))
		{
			if(global::loadedUSBConfig["disabled"].get<bool>())
			{
				std::cout << "Camera disabled, sleeping forever" << std::endl;
				while(true)
				{
					std::this_thread::sleep_for(10s);
				}
				return 0;
			}
		}
	}

	std::thread t(clientThread);

	std::future<void> jpgSaveThread;

	auto printFrame = [&](cv::Mat& img, std::vector<uchar>& jpeg, uint64_t timestamp, nlohmann::json& metaDataDump) {
		{
			std::unique_lock<std::mutex> lck(global::photoMutex);
			global::lastPhoto = std::move(img);
			global::lastJpeg = std::move(jpeg);
			global::photoMetadata = std::move(metaDataDump);
		}

		const bool stopScanPhoto = global::stopScanPhotoPending && global::isStopScanRunning();
		if(stopScanPhoto || global::isContinousScanRunning())
		{
			bool isPreviousFrameSaved = true;
			if(jpgSaveThread.valid() && jpgSaveThread.wait_for(0ms) != std::future_status::ready)
			{

				isPreviousFrameSaved = false;
				std::cerr << "[WARNING] Previous frame not saved yet - skipping this photo" << std::endl;
				if(stopScanPhoto)
					global::cam.requestFrameNow();
			}

			if(isPreviousFrameSaved)
			{
				const std::filesystem::path scanPath(stopScanPhoto ? global::getStopScanTarget() : global::getContinousScanTarget());
				const std::filesystem::path directory = scanPath / ("CAMERA_" + std::to_string(global::cameraNo));
				// mkdir -p
				std::error_code ec; // when this fails, saving the photo below reports it
				std::filesystem::create_directories(directory, ec);
				if(stopScanPhoto)
					global::stopScanPhotoPending = false;

				// Copy this frame and its metadata now, so the file name, image and metadata belong to the same frame.
				std::vector<uchar> jpegToSave;
				cv::Mat imgToSave;
				nlohmann::json metaToSave;
				{
					std::lock_guard<std::mutex> lck(global::photoMutex);
					jpegToSave = global::lastJpeg;
					if(jpegToSave.empty())
						imgToSave = global::lastPhoto.clone();
					metaToSave = global::photoMetadata;
				}

				// delegate frame saving to std::future (separate thread).
				jpgSaveThread = std::async(std::launch::async,
										   [directory,
											timestamp,
											stopScanPhoto,
											buf = std::move(jpegToSave),
											img = std::move(imgToSave),
											meta = std::move(metaToSave)]() mutable {
											   try
											   {
												   const auto start = std::chrono::high_resolution_clock::now();
												   const auto filename = directory.string() + "/" + global::prefix + std::to_string(timestamp);
												   const auto filenameJpg = filename + ".jpg";
												   const auto filenameMeta = filename + ".meta.json";
												   // An MJPEG camera's frame is written as it came; other formats are encoded here.
												   if(buf.empty())
													   cv::imencode(".jpg", img, buf);
												   std::ofstream file(filenameJpg, std::ios::binary);
												   file.write(reinterpret_cast<char*>(buf.data()), buf.size());
												   file.close();
												   if(!file)
													   throw std::runtime_error("cannot write " + filenameJpg);
												   const auto end = std::chrono::high_resolution_clock::now();
												   const auto duration = std::chrono::duration_cast<std::chrono::milliseconds>(end - start);
												   std::cout << "Wrote " << filenameJpg << " size :" << float(buf.size()) / (1024 * 1024) << " MB in "
															 << duration.count() << "ms" << std::endl;

												   // save metadata
												   std::ofstream metadataFile(filenameMeta);
												   metadataFile << meta.dump(4);
												   metadataFile.close();
												   std::cout << "Wrote " << filenameMeta << std::endl;
											   }
											   catch(const std::exception& e)
											   {
												   std::cerr << "Failed to save photo: " << e.what() << std::endl;
												   if(stopScanPhoto)
												   {
													   // Try again while the scan lasts, but do not fill the log at the frame rate.
													   std::this_thread::sleep_for(500ms);
													   if(global::isStopScanRunning())
													   {
														   global::stopScanPhotoPending = true;
														   global::cam.requestFrameNow();
													   }
												   }
											   }
										   });
			}
		}
	};

	global::cam.registerCallback(printFrame);
	const bool stated = global::cam.start(global::cameraNo, global::loadedUSBConfig, libcamera::StreamRole::StillCapture);
	if(!stated)
	{
		std::cerr << "Failed to start camera" << std::endl;
		return 1;
	}
	if(!global::loadedUSBConfig.is_object())
	{
		std::cout << "No config loaded, saving default config to " << global::configFileName << std::endl;
		try
		{
			std::ofstream file(global::configFileName);
			file << global::cam.getCameraConfig().dump(4);
			file.close();
		}
		catch(const std::exception& e)
		{
			std::cerr << "Failed to save default config: " << e.what() << std::endl;
		}
	}
	global::cam.capture(false);

	Address addr(Ipv4::any(), Port(portNo));
	Http::Endpoint server(addr);

	// Enable ReuseAddr to allow fast restarts
	auto opts = Http::Endpoint::options()
					.threads(1)
					.maxRequestSize(16 * 1024 * 1024) // 16 MB
					.flags(Tcp::Options::ReuseAddr);
	server.init(opts);

	server.setHandler(Http::make_handler<HelloHandler>());
	server.serve();

	global::cam.stop();
	std::cout << "Exiting" << std::endl;
	return 0;
}
