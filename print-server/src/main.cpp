#include <unistd.h>

#include <csignal>
#include <filesystem>
#include <iostream>

#include "common.h"
#include "http-server.h"

volatile std::sig_atomic_t g_signal_status = 0;

void signal_handler(int signal) {
  std::cout << "Caught signal " << signal << std::endl;
  server_stop();
}

bool does_sdcard_exist() {
  if (std::filesystem::exists(dev_file_storage_path) &&
      std::filesystem::exists(prod_file_storage_path)) {
    return true;
  } else {
    return false;
  }
}

int main(int argc, char* argv[]) {
  int         opt;
  int         port      = default_port;                   // Default port
  std::string file_path = prod_file_storage_path.data();  // Default file path

  if (!does_sdcard_exist()) {
    std::cerr << "SD card not found. Please ensure the SD card is mounted at "
                 "/mnt/sdcard."
              << std::endl;
    return 1;
  }

  /* Catch Ctrl-C and pkill signals */
  std::signal(SIGINT, signal_handler);
  std::signal(SIGTERM, signal_handler);

  while ((opt = getopt(argc, argv, "dp:h")) != -1) {
    switch (opt) {
      case 'd':
        file_path = dev_file_storage_path.data();
        std::cout << "Using development file storage path: " << file_path
                  << std::endl;
        break;
      case 'p':
        try {
          port = std::stoi(optarg);
        } catch (const std::invalid_argument& e) {
          std::cerr << "Invalid port number: " << optarg << std::endl;
          return -1;
        }
        std::cout << "Listening on port " << port << std::endl;
        break;
      default:
        std::cout << "Invalid option: " << static_cast<char>(opt) << std::endl;
      case 'h':
        std::cout << "Usage: " << argv[0] << " [options]" << std::endl;
        std::cout << "Options:" << std::endl;
        std::cout << "  -d    Use development file storage path" << std::endl;
        std::cout << "  -p    Port to listen on. Default is " << default_port
                  << std::endl;
        std::cout << "  -h    Show this help message" << std::endl;
        return 0;
    }
  }

  server_set_filepath(file_path);
  server_register_routes();

  server_run(port);

  return 0;
}