#include <unistd.h>

#include <iostream>

#include "common.h"
#include "print-handler.h"

int main(int argc, char* argv[]) {
  std::string dev_path;
  std::string image_path;
  std::string print_queue_name;
  std::string job_title = "print_job_1";
  int         opt;
  bool        add_printer = false;
  bool        print       = false;

  while ((opt = getopt(argc, argv, "ad:i:p:qlh")) != -1) {
    switch (opt) {
      case 'a':
        print_queue_name = optarg;
        add_printer      = true;
        break;
      case 'd':
        dev_path = optarg;
        std::cout << "Using device path: " << dev_path << std::endl;
        break;
      case 'i':
        image_path = optarg;
        std::cout << "Using image path: " << image_path << std::endl;
        break;
      case 'p':
        print_queue_name = optarg;
        print            = true;
        break;
      case 'l':
        // Get printer lists
        std::cout << "Listing available printers..." << std::endl;
        get_printer_list();
        return 0;
      case 'q':
        // Get only the print queues
        list_printer_queue();
        return 0;
      default:
        std::cout << "Invalid option: " << static_cast<char>(opt) << std::endl;
      case 'h':
        std::cout << "Usage: " << argv[0] << " [options]" << std::endl;
        std::cout << "Options:" << std::endl;
        std::cout << " -a    Add printer to queue. Requires -d to be set"
                  << std::endl;
        std::cout << " -p    Print image with specified print queue. Requires "
                     "-i to be set"
                  << std::endl;
        std::cout << " -d    Device path (gutenprint53+usb://...)" << std::endl;
        std::cout << " -i    Image path" << std::endl;
        std::cout << " -q    List available print queues" << std::endl;
        std::cout << " -l    List available printers not in a queue"
                  << std::endl;
        std::cout << " -h    Show this help message" << std::endl;
        return 0;
    }
  }

  if (print) {
    if (print_queue_name.empty() || image_path.empty()) {
      std::cerr << "Queue name and image path are required to start a print"
                << std::endl;
      return 1;
    }
    auto job_id = submit_print_job(print_queue_name, image_path, "print_job1");
    std::cout << "Started print job: " << job_id << std::endl;
    return 0;
  }

  if (add_printer) {
    if (dev_path.empty() || print_queue_name.empty()) {
      std::cerr << "Device path and print queue are required to add a printer."
                << std::endl;
      return 1;
    }
    addPrinterToCups(print_queue_name, dev_path, printer_driver.data());
    return 0;
  }
}
