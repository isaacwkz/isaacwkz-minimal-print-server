#pragma once

#include <functional>
#include <string>
#include <vector>

#include "printer-driver.h"

// Distributes print requests across the standard printer queues.
//
// Queues named printer_queue_name + N are discovered once, at construction.
// For each request, one device scan determines which queues are online (connected
// and accepting jobs), and copies are split by pending copy count across the
// online queues only. If submitting to a queue fails, its copies roll over to
// the next online queue.
class PrintScheduler {
 public:
  // Abstraction over PrinterDriver / CUPS calls for dependency injection.
  // Production callers use the default constructor, which binds to CUPS.
  struct Backend {
    std::function<bool(std::vector<PrinterDriver::QueueInfo>&)>  listQueues;
    std::function<bool(std::vector<PrinterDriver::DeviceInfo>&)> listDevices;
    std::function<PrinterDriver::Status(
        const PrinterDriver&, const std::vector<PrinterDriver::DeviceInfo>&)>
                                                                 checkStatus;
    std::function<int(const PrinterDriver&)>                     getPendingCopies;
    std::function<int(const PrinterDriver&)>                     getPendingJobs;
    std::function<int(const PrinterDriver&)>                     getCompletedJobs;
    std::function<int(PrinterDriver&, const std::string&, const std::string&,
                      int)>
                                                                 submitJob;
    std::function<std::string()>                                 lastError;
  };

  // One submitted CUPS job, returned so the caller can report/track it.
  struct Assignment {
    int queue_number;
    int copies;
    int job_id;  // CUPS job id (> 0)
  };

  // Outcome of a schedule() call, including any unplaced copies for caller
  // fallback / reporting.
  struct ScheduleResult {
    std::vector<Assignment> assignments;
    int                     requested_copies = 0;
    int                     submitted_copies = 0;
    int                     unplaced_copies  = 0;
    std::string             error;

    bool ok() const { return unplaced_copies == 0 && error.empty(); }
  };

  // Snapshot of a single configured print queue's status and job counts.
  struct QueueStatus {
    std::string           queue_name;
    int                   queue_number   = 0;
    PrinterDriver::Status status         = PrinterDriver::Status::Error;
    int                   pending_jobs   = -1;  // -1 if query failed
    int                   completed_jobs = -1;  // -1 if query failed
  };

  // Overall status snapshot across all discovered print queues.
  struct StatusResult {
    std::vector<QueueStatus> queues;
    int                      total_pending_jobs   = 0;
    int                      total_completed_jobs = 0;
    std::string              error;

    bool ok() const { return error.empty(); }
  };

  // Discovers the standard queues configured in CUPS.
  PrintScheduler();
  explicit PrintScheduler(Backend backend);

  static Backend defaultBackend();

  // Splits `copies` of `image_path` across online queues and submits them.
  ScheduleResult schedule(const std::string& image_path, int copies);

  // Returns status and pending/completed job counts across discovered queues.
  StatusResult getStatus() const;

  const std::vector<PrinterDriver>& printers() const { return printers_; }

 private:
  // Finds all "<printer_queue_name>N" queues. Called once from the ctor.
  void discoverQueues();

  // Extracts N from "<printer_queue_name>N". Returns -1 if not a match.
  static int parseQueueNumber(const std::string& queue_name);

  // Builds a CUPS job name using the print-job-<timestamp> convention.
  static std::string makeJobName();

  // Current outstanding load of a queue (pending copies; higher = busier).
  int currentLoad(const PrinterDriver& printer) const;

  // Decides how many copies each target gets. `targets` are indices into
  // printers_; the result is index-aligned with `targets`.
  std::vector<int> distribute(const std::vector<size_t>& targets,
                              int                        copies) const;

  Backend                    backend_;
  std::vector<PrinterDriver> printers_;
};
