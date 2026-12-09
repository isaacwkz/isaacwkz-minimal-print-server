#pragma once

#include <mutex>
#include <string>
#include <vector>

// Wraps a single CUPS print queue.
//
// Discovery and setup (listing USB devices / queues, creating a queue) don't
// belong to any particular queue, so they are static and can be called without
// constructing a PrinterDriver. Once a queue exists, construct a PrinterDriver
// with its queue number and use the instance methods to print / query it.
//
// The driver never writes to the console. Methods report success/failure via
// their return value; call lastError() for a human-readable failure reason.
class PrinterDriver {
 public:
  // RAII wrapper around the single static mutex shared across all
  // PrinterDriver instances. Acquiring this serializes multi-step
  // scheduling operations (scan -> online checks -> load queries -> submit).
  class ScopedLock {
   public:
    ScopedLock() : lock_(PrinterDriver::cups_mutex_) {}
    ScopedLock(const ScopedLock&)            = delete;
    ScopedLock& operator=(const ScopedLock&) = delete;

   private:
    std::unique_lock<std::recursive_mutex> lock_;
  };

  // Availability status of a print queue.
  enum class Status {
    Online,
    Printing,
    Unplugged,
    Paused,
    RejectingJobs,
    NotFound,
    Error,
  };

  static std::string statusToString(Status status);
  static bool        isAvailable(Status status);

  // A printer device detected by CUPS (not necessarily in a queue yet).
  struct DeviceInfo {
    std::string uri;   // e.g. "gutenprint53+usb://..."
    std::string info;  // human-readable description
  };

  // A configured CUPS print queue.
  struct QueueInfo {
    std::string name;
    std::string device_uri;      // empty if not reported
    std::string make_and_model;  // empty if not reported
    bool        is_default = false;
  };

  // Binds to the queue named printer_queue_name + queue_number
  // (e.g. 1 -> "print-queue-1").
  explicit PrinterDriver(int queue_number);

  // Builds the CUPS queue name for a given queue number.
  static std::string queueNameFor(int queue_number);

  // ---- Static: discovery / setup (no queue required) ----

  // Fills `devices` with USB printers detected by CUPS that may not yet be in
  // a queue. Returns false on failure.
  static bool getPrinterList(std::vector<DeviceInfo>& devices);

  // Fills `queues` with configured CUPS print queues. Returns false on failure.
  static bool listPrinterQueue(std::vector<QueueInfo>& queues);

  // Adds (or modifies) CUPS queue `queue_number` bound to the given device URI.
  static bool addPrinterToCups(int queue_number, const std::string& device_uri,
                               const std::string& ppd_model);

  // Removes the CUPS print queue with the given (arbitrary) name.
  static bool removePrinterFromCups(const std::string& queue_name);

  // ---- Instance: operations on this queue ----

  // Resumes this queue if paused/stopped and ensures it is accepting jobs
  // (equivalent to `cupsenable` + `cupsaccept`). Returns false on failure.
  bool enableQueue();

  // Submits an image file to this queue.
  // Returns the job id (> 0) on success, -1 on failure.
  int submitPrintJob(const std::string& image_path, const std::string& job_name,
                     int copies = 1);

  // Checks queue state and USB presence against a device list from
  // getPrinterList(), returning the specific availability status.
  Status checkStatus(const std::vector<DeviceInfo>& devices) const;

  // Returns true if this queue exists, is not paused/stopped, is accepting
  // jobs, and its device is currently reported by CUPS (physically connected).
  // This performs a device scan, so prefer the overload below when checking
  // several queues.
  bool isOnline() const;

  // Same as above, but checks against a device list previously obtained from
  // getPrinterList(), so many queues can share a single scan.
  bool isOnline(const std::vector<DeviceInfo>& devices) const;

  // Returns the number of active (pending/held/processing) jobs on this
  // queue, or -1 on failure.
  int getPendingJobCount() const;

  // Returns the total number of remaining copies across all active
  // (pending/held/processing) jobs on this queue, or -1 on failure.
  int getPendingCopyCount() const;

  // Returns the number of completed jobs (IPP_JSTATE_COMPLETED) on this
  // queue, or -1 on failure.
  int getCompletedJobCount() const;

  // Reason for the most recent failure on this thread (from CUPS).
  static std::string lastError();

  int                queueNumber() const { return queue_number_; }
  const std::string& queueName() const { return queue_name_; }

 private:
  static std::recursive_mutex cups_mutex_;

  int         queue_number_;
  std::string queue_name_;
};
