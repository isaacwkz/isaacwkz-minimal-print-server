#include "printer-driver.h"

#include <cups/cups.h>

#include <algorithm>
#include <string_view>
#include <utility>

#include "common.h"

std::recursive_mutex PrinterDriver::cups_mutex_;

namespace {

thread_local std::string last_error_msg;

void clearLastError() { last_error_msg.clear(); }

void setLastError(const std::string& msg) { last_error_msg = msg; }

void setLastErrorFromCups() {
  const char* err = cupsLastErrorString();
  last_error_msg  = (err && err[0] != '\0') ? err : "Unknown CUPS error";
}

struct CupsConnection {
  http_t* http = nullptr;

  CupsConnection() {
    http =
        httpConnect2(cupsServer(), ippPort(), nullptr, AF_UNSPEC,
                     cupsEncryption(), 1, cups_timeout_seconds * 1000, nullptr);
    if (http != nullptr) {
      httpSetTimeout(http, static_cast<double>(cups_timeout_seconds), nullptr,
                     nullptr);
    }
  }

  ~CupsConnection() {
    if (http != nullptr) {
      httpClose(http);
    }
  }

  CupsConnection(const CupsConnection&)            = delete;
  CupsConnection& operator=(const CupsConnection&) = delete;
};

}  // namespace

PrinterDriver::PrinterDriver(int queue_number)
    : queue_number_(queue_number), queue_name_(queueNameFor(queue_number)) {}

std::string PrinterDriver::lastError() {
  if (!last_error_msg.empty()) {
    return last_error_msg;
  }
  const char* err = cupsLastErrorString();
  return err ? err : "";
}

std::string PrinterDriver::statusToString(Status status) {
  switch (status) {
    case Status::Online:
      return "online";
    case Status::Printing:
      return "printing";
    case Status::Unplugged:
      return "USB device unplugged";
    case Status::Paused:
      return "queue paused/stopped";
    case Status::RejectingJobs:
      return "queue rejecting jobs";
    case Status::NotFound:
      return "queue not found in CUPS";
    case Status::Error:
      return "CUPS query error";
  }
  return "unknown";
}

bool PrinterDriver::isAvailable(Status status) {
  return status == Status::Online || status == Status::Printing;
}

std::string PrinterDriver::queueNameFor(int queue_number) {
  return std::string(printer_queue_name) + std::to_string(queue_number);
}

int PrinterDriver::submitPrintJob(const std::string& image_path,
                                  const std::string& job_name, int copies) {
  ScopedLock lock;
  if (image_path.empty()) {
    setLastError("Image path is empty");
    return -1;
  }
  if (copies <= 0) {
    setLastError("Copies must be greater than zero");
    return -1;
  }

  CupsConnection conn;
  if (conn.http == nullptr) {
    setLastError(
        "Failed to connect to CUPS server (timeout or daemon unavailable)");
    return -1;
  }

  cups_option_t* options     = nullptr;
  int            num_options = 0;

  // num_options = cupsAddOption("PageSize", "Postcard", num_options, &options);
  num_options = cupsAddOption("StpBorderless", "True", num_options, &options);
  num_options = cupsAddOption("fit-to-page", "true", num_options, &options);
  num_options = cupsAddOption(CUPS_COPIES, std::to_string(copies).c_str(),
                              num_options, &options);

  // Submit the image directly to CUPS (returns job_id > 0 on success)
  int job_id =
      cupsPrintFile2(conn.http, queue_name_.c_str(), image_path.c_str(),
                     job_name.c_str(), num_options, options);

  cupsFreeOptions(num_options, options);

  if (job_id == 0) {
    setLastErrorFromCups();
    return -1;
  }

  clearLastError();
  return job_id;
}

bool PrinterDriver::getPrinterList(std::vector<DeviceInfo>& devices) {
  ScopedLock lock;
  devices.clear();

  CupsConnection conn;
  if (conn.http == nullptr) {
    setLastError(
        "Failed to connect to CUPS server (timeout or daemon unavailable)");
    return false;
  }

  // Build a CUPS-Get-Devices IPP request
  ipp_t* request = ippNewRequest(CUPS_GET_DEVICES);

  // Limit to gutenprint53+usb and standard usb backends.
  const char* include_schemes[] = {"gutenprint53+usb", "usb"};
  ippAddStrings(request, IPP_TAG_OPERATION, IPP_TAG_NAME, "include-schemes", 2,
                nullptr, include_schemes);
  // Keep cups-deviced timeout just below the HTTP socket timeout so healthy
  // devices are still returned cleanly before a hung backend blocks us.
  ippAddInteger(request, IPP_TAG_OPERATION, IPP_TAG_INTEGER, "timeout",
                std::max(1, cups_timeout_seconds - 1));

  // Send request to the local CUPS server
  ipp_t* response = cupsDoRequest(conn.http, request, "/");

  if (response == nullptr || ippGetStatusCode(response) > IPP_OK_CONFLICT) {
    setLastErrorFromCups();
    ippDelete(response);
    return false;
  }

  // Iterate through the returned device attributes. Each device is a group of
  // IPP_TAG_PRINTER attributes; groups are separated by an unnamed attribute.
  DeviceInfo current;
  auto       flush = [&]() {
    if (!current.uri.empty() || !current.info.empty()) {
      devices.push_back(current);
    }
    current = DeviceInfo{};
  };

  for (ipp_attribute_t* attr = ippFirstAttribute(response); attr != nullptr;
       attr                  = ippNextAttribute(response)) {
    const char* name = ippGetName(attr);
    if (ippGetGroupTag(attr) != IPP_TAG_PRINTER || name == nullptr) {
      flush();
      continue;
    }
    const char* value = ippGetString(attr, 0, nullptr);
    if (value == nullptr) continue;

    std::string attr_name(name);
    if (attr_name == "device-uri") {
      current.uri = value;
    } else if (attr_name == "device-info") {
      current.info = value;
    }
  }
  flush();

  ippDelete(response);
  clearLastError();
  return true;
}

bool PrinterDriver::addPrinterToCups(int                queue_number,
                                     const std::string& device_uri,
                                     const std::string& ppd_model) {
  ScopedLock     lock;
  CupsConnection conn;
  if (conn.http == nullptr) {
    setLastError(
        "Failed to connect to CUPS server (timeout or daemon unavailable)");
    return false;
  }

  ipp_t* request = ippNewRequest(CUPS_ADD_MODIFY_PRINTER);

  // Target printer URI must follow the format:
  // ipp://localhost/printers/<queueName>
  std::string printer_uri =
      "ipp://localhost/printers/" + queueNameFor(queue_number);
  ippAddString(request, IPP_TAG_OPERATION, IPP_TAG_URI, "printer-uri", nullptr,
               printer_uri.c_str());

  // Bind the raw USB URI and driver model
  ippAddString(request, IPP_TAG_PRINTER, IPP_TAG_URI, "device-uri", nullptr,
               device_uri.c_str());
  ippAddString(request, IPP_TAG_PRINTER, IPP_TAG_NAME, "ppd-name", nullptr,
               ppd_model.c_str());

  // Enable the printer and allow it to accept jobs (equivalent to -E)
  ippAddBoolean(request, IPP_TAG_PRINTER, "printer-is-accepting-jobs", 1);
  ippAddInteger(request, IPP_TAG_PRINTER, IPP_TAG_ENUM, "printer-state",
                IPP_PRINTER_IDLE);
  ippAddString(request, IPP_TAG_PRINTER, IPP_TAG_NAME, "printer-error-policy",
               nullptr, "retry-current-job");

  // Administrative requests must be sent to the "/admin/" resource path
  ipp_t* response = cupsDoRequest(conn.http, request, "/admin/");

  if (response == nullptr || ippGetStatusCode(response) > IPP_OK_CONFLICT) {
    setLastErrorFromCups();
    ippDelete(response);
    return false;
  }

  ippDelete(response);
  clearLastError();
  return true;
}

bool PrinterDriver::removePrinterFromCups(const std::string& queue_name) {
  ScopedLock lock;
  if (queue_name.empty()) {
    setLastError("Queue name is empty");
    return false;
  }

  CupsConnection conn;
  if (conn.http == nullptr) {
    setLastError(
        "Failed to connect to CUPS server (timeout or daemon unavailable)");
    return false;
  }

  ipp_t*      request     = ippNewRequest(CUPS_DELETE_PRINTER);
  std::string printer_uri = "ipp://localhost/printers/" + queue_name;
  ippAddString(request, IPP_TAG_OPERATION, IPP_TAG_URI, "printer-uri", nullptr,
               printer_uri.c_str());

  ipp_t* response = cupsDoRequest(conn.http, request, "/admin/");
  if (response == nullptr || ippGetStatusCode(response) > IPP_OK_CONFLICT) {
    setLastErrorFromCups();
    ippDelete(response);
    return false;
  }

  ippDelete(response);
  clearLastError();
  return true;
}

bool PrinterDriver::enableQueue() {
  ScopedLock     lock;
  CupsConnection conn;
  if (conn.http == nullptr) {
    setLastError(
        "Failed to connect to CUPS server (timeout or daemon unavailable)");
    return false;
  }

  std::string printer_uri = "ipp://localhost/printers/" + queue_name_;

  auto send_admin_op = [&](ipp_op_t op) {
    ipp_t* request = ippNewRequest(op);
    ippAddString(request, IPP_TAG_OPERATION, IPP_TAG_URI, "printer-uri",
                 nullptr, printer_uri.c_str());
    ipp_t* response = cupsDoRequest(conn.http, request, "/admin/");
    if (response == nullptr || ippGetStatusCode(response) > IPP_OK_CONFLICT) {
      setLastErrorFromCups();
      ippDelete(response);
      return false;
    }
    ippDelete(response);
    return true;
  };

  if (!send_admin_op(IPP_OP_RESUME_PRINTER) ||
      !send_admin_op(CUPS_ACCEPT_JOBS)) {
    return false;
  }

  clearLastError();
  return true;
}

bool PrinterDriver::listPrinterQueue(std::vector<QueueInfo>& queues) {
  ScopedLock lock;
  queues.clear();

  CupsConnection conn;
  if (conn.http == nullptr) {
    setLastError(
        "Failed to connect to CUPS server (timeout or daemon unavailable)");
    return false;
  }

  cups_dest_t* dests     = nullptr;
  int          num_dests = cupsGetDests2(conn.http, &dests);

  // cupsGetDests2 returns 0 both for "no queues" and on error; distinguish via
  // the last IPP status ("not found" just means no queues configured).
  if (num_dests == 0 && cupsLastError() > IPP_OK_CONFLICT &&
      cupsLastError() != IPP_STATUS_ERROR_NOT_FOUND) {
    setLastErrorFromCups();
    return false;
  }

  for (int i = 0; i < num_dests; ++i) {
    const cups_dest_t& dest = dests[i];
    const char*        uri =
        cupsGetOption("device-uri", dest.num_options, dest.options);
    const char* make_model =
        cupsGetOption("printer-make-and-model", dest.num_options, dest.options);

    QueueInfo q;
    q.name           = dest.name ? dest.name : "";
    q.device_uri     = uri ? uri : "";
    q.make_and_model = make_model ? make_model : "";
    q.is_default     = dest.is_default != 0;
    queues.push_back(std::move(q));
  }

  cupsFreeDests(num_dests, dests);
  clearLastError();
  return true;
}

int PrinterDriver::getPendingJobCount() const {
  ScopedLock     lock;
  CupsConnection conn;
  if (conn.http == nullptr) {
    setLastError(
        "Failed to connect to CUPS server (timeout or daemon unavailable)");
    return -1;
  }

  cups_job_t* jobs = nullptr;

  // Active jobs = pending, held or currently processing (not yet completed)
  int num_jobs = cupsGetJobs2(conn.http, &jobs, queue_name_.c_str(), 0,
                              CUPS_WHICHJOBS_ACTIVE);

  if (num_jobs < 0) {
    setLastErrorFromCups();
    return -1;
  }

  cupsFreeJobs(num_jobs, jobs);
  clearLastError();
  return num_jobs;
}

int PrinterDriver::getCompletedJobCount() const {
  ScopedLock     lock;
  CupsConnection conn;
  if (conn.http == nullptr) {
    setLastError(
        "Failed to connect to CUPS server (timeout or daemon unavailable)");
    return -1;
  }

  cups_job_t* jobs     = nullptr;
  int         num_jobs = cupsGetJobs2(conn.http, &jobs, queue_name_.c_str(), 0,
                                      CUPS_WHICHJOBS_COMPLETED);
  if (num_jobs < 0) {
    setLastErrorFromCups();
    return -1;
  }

  int completed = 0;
  for (int i = 0; i < num_jobs; ++i) {
    if (jobs[i].state == IPP_JSTATE_COMPLETED) {
      ++completed;
    }
  }

  cupsFreeJobs(num_jobs, jobs);
  clearLastError();
  return completed;
}

int PrinterDriver::getPendingCopyCount() const {
  ScopedLock     lock;
  CupsConnection conn;
  if (conn.http == nullptr) {
    setLastError(
        "Failed to connect to CUPS server (timeout or daemon unavailable)");
    return -1;
  }

  ipp_t*      request     = ippNewRequest(IPP_OP_GET_JOBS);
  std::string printer_uri = "ipp://localhost/printers/" + queue_name_;
  ippAddString(request, IPP_TAG_OPERATION, IPP_TAG_URI, "printer-uri", nullptr,
               printer_uri.c_str());
  ippAddString(request, IPP_TAG_OPERATION, IPP_TAG_KEYWORD, "which-jobs",
               nullptr, "not-completed");
  const char* req_attrs[] = {"job-id", "copies", "job-impressions-completed"};
  ippAddStrings(request, IPP_TAG_OPERATION, IPP_TAG_KEYWORD,
                "requested-attributes", 3, nullptr, req_attrs);

  ipp_t* response = cupsDoRequest(conn.http, request, "/");
  if (response == nullptr || ippGetStatusCode(response) > IPP_OK_CONFLICT) {
    setLastErrorFromCups();
    ippDelete(response);
    return -1;
  }

  int  total_copies  = 0;
  bool in_job        = false;
  int  job_copies    = 1;
  int  job_completed = 0;

  auto flush = [&]() {
    if (in_job) {
      total_copies += std::max(1, job_copies - job_completed);
    }
    in_job        = false;
    job_copies    = 1;
    job_completed = 0;
  };

  for (ipp_attribute_t* attr = ippFirstAttribute(response); attr != nullptr;
       attr                  = ippNextAttribute(response)) {
    const char* name = ippGetName(attr);
    if (ippGetGroupTag(attr) != IPP_TAG_JOB || name == nullptr) {
      flush();
      continue;
    }

    in_job = true;
    std::string attr_name(name);
    if (attr_name == "copies") {
      int val = ippGetInteger(attr, 0);
      if (val > 0) job_copies = val;
    } else if (attr_name == "job-impressions-completed") {
      int val = ippGetInteger(attr, 0);
      if (val > 0) job_completed = val;
    }
  }
  flush();

  ippDelete(response);
  clearLastError();
  return total_copies;
}

bool PrinterDriver::isOnline() const {
  ScopedLock              lock;
  std::vector<DeviceInfo> devices;
  if (!getPrinterList(devices)) {
    return false;
  }
  return isOnline(devices);
}

PrinterDriver::Status PrinterDriver::checkStatus(
    const std::vector<DeviceInfo>& devices) const {
  ScopedLock     lock;
  CupsConnection conn;
  if (conn.http == nullptr) {
    setLastError(
        "Failed to connect to CUPS server (timeout or daemon unavailable)");
    return Status::Error;
  }

  // Query queue attributes directly so we also detect paused queues or queues
  // that are rejecting jobs.
  ipp_t*      request     = ippNewRequest(IPP_OP_GET_PRINTER_ATTRIBUTES);
  std::string printer_uri = "ipp://localhost/printers/" + queue_name_;
  ippAddString(request, IPP_TAG_OPERATION, IPP_TAG_URI, "printer-uri", nullptr,
               printer_uri.c_str());
  const char* req_attrs[] = {"device-uri", "printer-state",
                             "printer-state-reasons",
                             "printer-is-accepting-jobs"};
  ippAddStrings(request, IPP_TAG_OPERATION, IPP_TAG_KEYWORD,
                "requested-attributes", 4, nullptr, req_attrs);

  ipp_t* response = cupsDoRequest(conn.http, request, "/");
  if (response == nullptr) {
    setLastErrorFromCups();
    return Status::Error;
  }

  ipp_status_t status = ippGetStatusCode(response);
  if (status == IPP_STATUS_ERROR_NOT_FOUND) {
    setLastErrorFromCups();
    ippDelete(response);
    return Status::NotFound;
  }
  if (status > IPP_OK_CONFLICT) {
    setLastErrorFromCups();
    ippDelete(response);
    return Status::Error;
  }

  ipp_attribute_t* state_attr =
      ippFindAttribute(response, "printer-state", IPP_TAG_ENUM);
  const int printer_state =
      state_attr != nullptr ? ippGetInteger(state_attr, 0) : IPP_PRINTER_IDLE;
  if (printer_state == IPP_PRINTER_STOPPED) {
    ippDelete(response);
    clearLastError();
    return Status::Paused;
  }

  ipp_attribute_t* accepting_attr =
      ippFindAttribute(response, "printer-is-accepting-jobs", IPP_TAG_BOOLEAN);
  if (accepting_attr != nullptr && ippGetBoolean(accepting_attr, 0) == 0) {
    ippDelete(response);
    clearLastError();
    return Status::RejectingJobs;
  }

  // While a job is actively printing, gutenprint53+usb holds an exclusive claim
  // on the USB interface so CUPS_GET_DEVICES temporarily omits the printer.
  if (printer_state == IPP_PRINTER_PROCESSING) {
    bool             offline    = false;
    ipp_attribute_t* reasons    = ippFindAttribute(
        response, "printer-state-reasons", IPP_TAG_KEYWORD);
    if (reasons != nullptr) {
      constexpr std::string_view offline_prefix = "offline-report";
      const int                  count          = ippGetCount(reasons);
      for (int i = 0; i < count; ++i) {
        const char* r = ippGetString(reasons, i, nullptr);
        if (r != nullptr &&
            std::string_view(r).compare(0, offline_prefix.size(),
                                        offline_prefix) == 0) {
          offline = true;
          break;
        }
      }
    }
    ippDelete(response);
    clearLastError();
    return offline ? Status::Unplugged : Status::Printing;
  }

  ipp_attribute_t* uri_attr =
      ippFindAttribute(response, "device-uri", IPP_TAG_URI);
  const char* uri =
      uri_attr != nullptr ? ippGetString(uri_attr, 0, nullptr) : nullptr;
  std::string device_uri = uri ? uri : "";
  ippDelete(response);
  clearLastError();

  if (device_uri.empty()) {
    return Status::Unplugged;
  }

  // USB queues stay "idle" in CUPS even when unplugged, so check the device is
  // actually present.
  for (const auto& d : devices) {
    if (d.uri == device_uri) return Status::Online;
  }
  return Status::Unplugged;
}

bool PrinterDriver::isOnline(const std::vector<DeviceInfo>& devices) const {
  return isAvailable(checkStatus(devices));
}
