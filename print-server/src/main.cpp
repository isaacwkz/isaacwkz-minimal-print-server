#include <unistd.h>

#include <atomic>
#include <csignal>
#include <exception>
#include <filesystem>
#include <iostream>
#include <string>

#include "common.h"
#include "http-server.h"
#include "logger.h"
#include "print-scheduler.h"

namespace {

volatile std::sig_atomic_t g_signal_status = 0;
std::atomic<HttpServer*>   g_active_server{nullptr};

void signalHandler(int signal) {
  g_signal_status    = signal;
  HttpServer* server = g_active_server.load();
  if (server != nullptr) {
    server->stop();
  }
}

bool doesSdcardExist(const std::string& storage_path) {
  return std::filesystem::exists(storage_path);
}

void printUsage(const char* prog_name) {
  std::cout << "Usage: " << prog_name << " [options]" << std::endl;
  std::cout << "Options:" << std::endl;
  std::cout << "  -d    Use development file storage path" << std::endl;
  std::cout << "  -p    Port to listen on. Default is " << default_port
            << std::endl;
  std::cout << "  -h    Show this help message" << std::endl;
}

}  // namespace

int main(int argc, char* argv[]) {
  int         opt;
  int         port      = default_port;                   // Default port
  std::string file_path = prod_file_storage_path.data();  // Default file path

  while ((opt = getopt(argc, argv, "dp:h")) != -1) {
    switch (opt) {
      case 'd':
        file_path = dev_file_storage_path.data();
        logger::info("Using development file storage path: " + file_path);
        break;
      case 'p':
        try {
          size_t pos = 0;
          port       = std::stoi(optarg, &pos);
          if (pos != std::string(optarg).size() || port < 1 || port > 65535) {
            logger::error(std::string("Invalid port number: ") + optarg);
            return 1;
          }
        } catch (const std::exception&) {
          logger::error(std::string("Invalid port number: ") + optarg);
          return 1;
        }
        logger::info("Configured listening port: " + std::to_string(port));
        break;
      case 'h':
        printUsage(argv[0]);
        return 0;
      default:
        printUsage(argv[0]);
        return 1;
    }
  }

  if (!doesSdcardExist(file_path)) {
    logger::error("Storage path not found: " + file_path +
                  ". Ensure the SD card is mounted at /mnt/sdcard.");
    return 1;
  }

  PrintScheduler scheduler;
  HttpServer     server(
      file_path,
      [&scheduler](const std::string& image_path, int copies) {
        return scheduler.schedule(image_path, copies);
      },
      [&scheduler]() { return scheduler.getStatus(); });

  /* Catch Ctrl-C and pkill signals */
  g_active_server.store(&server);
  std::signal(SIGINT, signalHandler);
  std::signal(SIGTERM, signalHandler);

  bool ok = server.run(port);
  g_active_server.store(nullptr);

  if (g_signal_status != 0) {
    logger::info("Server stopped due to signal " +
                 std::to_string(g_signal_status));
    return 0;
  }

  return ok ? 0 : 1;
}
