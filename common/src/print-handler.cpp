#include <cups/cups.h>

#include <iostream>

int submit_print_job(const std::string& queue_name,
                     const std::string& jpeg_path, const std::string& job_name,
                     int copies = 1) {
  cups_option_t* options     = nullptr;
  int            num_options = 0;

  // num_options = cupsAddOption("PageSize", "Postcard", num_options, &options);
  num_options = cupsAddOption("StpBorderless", "True", num_options, &options);
  num_options = cupsAddOption("fit-to-page", "true", num_options, &options);
  num_options = cupsAddOption(CUPS_COPIES, std::to_string(copies).c_str(),
                              num_options, &options);

  // Submit the JPEG directly to CUPS (returns job_id > 0 on success)
  int job_id = cupsPrintFile(queue_name.c_str(), jpeg_path.c_str(),
                             job_name.c_str(), num_options, options);

  cupsFreeOptions(num_options, options);

  if (job_id == 0) {
    std::cerr << "cupsPrintFile failed: " << cupsLastErrorString() << std::endl;
    return -1;
  }

  return job_id;
}

void get_printer_list(void) {
  // Build a CUPS-Get-Devices IPP request
  ipp_t* request = ippNewRequest(CUPS_GET_DEVICES);

  // Optional: limit only to the "usb" backend to make it instant
  const char* include_schemes[] = {"usb"};
  ippAddStrings(request, IPP_TAG_OPERATION, IPP_TAG_NAME, "include-schemes", 1,
                nullptr, include_schemes);

  // Send request to the local CUPS server
  ipp_t* response = cupsDoRequest(CUPS_HTTP_DEFAULT, request, "/");

  if (ippGetStatusCode(response) > IPP_OK_CONFLICT) {
    std::cerr << "CUPS Error: " << cupsLastErrorString() << std::endl;
    ippDelete(response);
    return;
  }

  // Iterate through the returned device attributes
  for (ipp_attribute_t* attr = ippFirstAttribute(response); attr != nullptr;
       attr                  = ippNextAttribute(response)) {
    // Attributes are grouped by IPP_TAG_PRINTER separated by IPP_TAG_ZERO
    if (ippGetGroupTag(attr) == IPP_TAG_PRINTER) {
      const char* name = ippGetName(attr);
      if (name && std::string(name) == "device-uri") {
        std::cout << "Raw Device URI: " << ippGetString(attr, 0, nullptr)
                  << std::endl;
      } else if (name && std::string(name) == "device-info") {
        std::cout << "Device Info:    " << ippGetString(attr, 0, nullptr)
                  << std::endl;
      }
    }
  }

  ippDelete(response);
  return;
}

bool addPrinterToCups(const std::string& queueName,
                      const std::string& deviceUri,
                      const std::string& ppdModel) {
  ipp_t* request = ippNewRequest(CUPS_ADD_MODIFY_PRINTER);

  // Target printer URI must follow the format:
  // ipp://localhost/printers/<queueName>
  std::string printerUri = "ipp://localhost/printers/" + queueName;
  ippAddString(request, IPP_TAG_OPERATION, IPP_TAG_URI, "printer-uri", nullptr,
               printerUri.c_str());

  // Bind the raw USB URI and driver model
  ippAddString(request, IPP_TAG_PRINTER, IPP_TAG_URI, "device-uri", nullptr,
               deviceUri.c_str());
  ippAddString(request, IPP_TAG_PRINTER, IPP_TAG_NAME, "ppd-name", nullptr,
               ppdModel.c_str());

  // Enable the printer and allow it to accept jobs (equivalent to -E)
  ippAddBoolean(request, IPP_TAG_PRINTER, "printer-is-accepting-jobs", 1);
  ippAddInteger(request, IPP_TAG_PRINTER, IPP_TAG_ENUM, "printer-state",
                IPP_PRINTER_IDLE);

  // Administrative requests must be sent to the "/admin/" resource path
  ipp_t* response = cupsDoRequest(CUPS_HTTP_DEFAULT, request, "/admin/");

  if (ippGetStatusCode(response) > IPP_OK_CONFLICT) {
    std::cerr << "Failed to add printer: " << cupsLastErrorString()
              << std::endl;
    ippDelete(response);
    return false;
  }

  ippDelete(response);
  return true;
}

void list_printer_queue(void) {
  cups_dest_t* dests     = nullptr;
  int          num_dests = cupsGetDests(&dests);

  for (int i = 0; i < num_dests; ++i) {
    const cups_dest_t& dest = dests[i];
    const char*        uri =
        cupsGetOption("device-uri", dest.num_options, dest.options);
    const char* makeModel =
        cupsGetOption("printer-make-and-model", dest.num_options, dest.options);

    std::cout << dest.name << " | URI: " << (uri ? uri : "N/A")
              << " | Driver: " << (makeModel ? makeModel : "N/A")
              << (dest.is_default ? " [DEFAULT]" : "") << std::endl;
  }

  cupsFreeDests(num_dests, dests);
}
