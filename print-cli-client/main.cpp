#include <unistd.h>

#include <iostream>
#include <string>
#include <vector>

#include "common.h"
#include "printer-driver.h"

namespace {

// Parses a queue number (>= 0) from a CLI argument. Returns -1 if invalid.
int parseQueueNumber(const char* arg) {
  try {
    size_t pos = 0;
    int    n   = std::stoi(arg, &pos);
    if (pos == std::string(arg).size() && n >= 0) return n;
  } catch (const std::exception&) {
  }
  std::cerr << "Invalid queue number: " << arg << std::endl;
  return -1;
}

// Parses a strictly positive integer (>= 1) from a CLI argument. Returns -1 if
// invalid.
int parsePositiveInt(const char* arg, const char* label) {
  try {
    size_t pos = 0;
    int    n   = std::stoi(arg, &pos);
    if (pos == std::string(arg).size() && n >= 1) return n;
  } catch (const std::exception&) {
  }
  std::cerr << "Invalid " << label << ": " << arg << std::endl;
  return -1;
}

void printError(const std::string& what) {
  std::cerr << what << ": " << PrinterDriver::lastError() << std::endl;
}

void printUsage(const char* prog_name) {
  std::cout << "Usage: " << prog_name << " <action> [options]\n\n"
            << "Actions:\n"
            << "  -l            List connected USB printer devices\n"
            << "  -q            List configured CUPS print queues\n"
            << "  -a N          Add printer as " << printer_queue_name
            << "N (requires -d)\n"
            << "  -r NAME       Remove CUPS queue by full name (e.g. "
            << printer_queue_name << "1)\n"
            << "  -e N          Enable/resume " << printer_queue_name << "N\n"
            << "  -p N          Print image on " << printer_queue_name
            << "N (requires -i, optional -n)\n"
            << "  -c N          Show pending copy count on "
            << printer_queue_name << "N\n"
            << "  -h            Show this help message\n\n"
            << "Options:\n"
            << "  -d URI        Device URI from -l (e.g. gutenprint53+usb://...)\n"
            << "  -i PATH       Path to image file to print\n"
            << "  -n COPIES     Number of copies to print (default: 1)\n\n"
            << "Examples:\n"
            << "  " << prog_name << " -l\n"
            << "  " << prog_name << " -a 1 -d \"gutenprint53+usb://...\"\n"
            << "  " << prog_name << " -e 1\n"
            << "  " << prog_name
            << " -p 1 -i /mnt/sdcard/print-store/.../image.png -n 2\n"
            << "  " << prog_name << " -r old-queue-name\n";
}

}  // namespace

int main(int argc, char* argv[]) {
  std::string dev_path;
  std::string image_path;
  std::string remove_queue_name;
  int         queue_number = -1;
  int         copies       = 1;
  std::string job_title    = "print_job_1";
  int         opt;
  bool        add_printer    = false;
  bool        remove_printer = false;
  bool        print          = false;

  while ((opt = getopt(argc, argv, "a:r:e:d:i:p:n:c:qlh")) != -1) {
    switch (opt) {
      case 'a':
        queue_number = parseQueueNumber(optarg);
        if (queue_number < 0) return 1;
        add_printer = true;
        break;
      case 'r':
        remove_queue_name = optarg;
        remove_printer    = true;
        break;
      case 'e': {
        int queue = parseQueueNumber(optarg);
        if (queue < 0) return 1;
        PrinterDriver driver(queue);
        if (!driver.enableQueue()) {
          printError("Failed to enable " + driver.queueName());
          return 1;
        }
        std::cout << "Enabled " << driver.queueName() << std::endl;
        return 0;
      }
      case 'd':
        dev_path = optarg;
        std::cout << "Using device path: " << dev_path << std::endl;
        break;
      case 'i':
        image_path = optarg;
        std::cout << "Using image path: " << image_path << std::endl;
        break;
      case 'p':
        queue_number = parseQueueNumber(optarg);
        if (queue_number < 0) return 1;
        print = true;
        break;
      case 'n':
        copies = parsePositiveInt(optarg, "copy count");
        if (copies < 0) return 1;
        break;
      case 'c': {
        int queue = parseQueueNumber(optarg);
        if (queue < 0) return 1;
        PrinterDriver driver(queue);
        int           pending = driver.getPendingCopyCount();
        if (pending < 0) {
          printError("Failed to get pending copies for " + driver.queueName());
          return 1;
        }
        std::cout << pending << std::endl;
        return 0;
      }
      case 'l': {
        // Get printer lists
        std::cout << "Listing available printers..." << std::endl;
        std::vector<PrinterDriver::DeviceInfo> devices;
        if (!PrinterDriver::getPrinterList(devices)) {
          printError("Failed to list printers");
          return 1;
        }
        for (const auto& d : devices) {
          std::cout << "Raw Device URI: " << d.uri << std::endl;
          std::cout << "Device Info:    " << d.info << std::endl;
        }
        return 0;
      }
      case 'q': {
        // Get only the print queues
        std::vector<PrinterDriver::QueueInfo> queues;
        if (!PrinterDriver::listPrinterQueue(queues)) {
          printError("Failed to list print queues");
          return 1;
        }
        for (const auto& q : queues) {
          std::cout << q.name << " | URI: "
                    << (q.device_uri.empty() ? "N/A" : q.device_uri)
                    << " | Driver: "
                    << (q.make_and_model.empty() ? "N/A" : q.make_and_model)
                    << (q.is_default ? " [DEFAULT]" : "") << std::endl;
        }
        return 0;
      }
      case 'h':
        printUsage(argv[0]);
        return 0;
      default:
        printUsage(argv[0]);
        return 1;
    }
  }

  if (print) {
    if (image_path.empty()) {
      std::cerr << "Image path (-i) is required to start a print"
                << std::endl;
      return 1;
    }
    PrinterDriver driver(queue_number);
    for (int c = 0; c < copies; ++c) {
      auto job_id = driver.submitPrintJob(image_path, job_title, 1);
      if (job_id < 0) {
        printError("Failed to submit print job to " + driver.queueName());
        return 1;
      }
      std::cout << "Started print job: " << job_id << std::endl;
    }
    return 0;
  }

  if (add_printer) {
    if (dev_path.empty()) {
      std::cerr << "Device path (-d) is required to add a printer."
                << std::endl;
      return 1;
    }
    if (!PrinterDriver::addPrinterToCups(queue_number, dev_path,
                                         printer_driver.data())) {
      printError("Failed to add printer as " +
                 PrinterDriver::queueNameFor(queue_number));
      return 1;
    }
    std::cout << "Added printer as " << PrinterDriver::queueNameFor(queue_number)
              << std::endl;
    return 0;
  }

  if (remove_printer) {
    if (remove_queue_name.empty()) {
      std::cerr << "Queue name (-r) cannot be empty." << std::endl;
      return 1;
    }
    if (!PrinterDriver::removePrinterFromCups(remove_queue_name)) {
      printError("Failed to remove printer queue " + remove_queue_name);
      return 1;
    }
    std::cout << "Removed printer queue " << remove_queue_name << std::endl;
    return 0;
  }

  printUsage(argv[0]);
  return 1;
}
