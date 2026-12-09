#include "print-scheduler.h"

#include <algorithm>
#include <cctype>
#include <ctime>
#include <sstream>
#include <string_view>
#include <utility>

#include "common.h"
#include "logger.h"

/*
 * Flow
 * ----
 *   PrintScheduler() -> discoverQueues()   (once)
 *     keep only "<printer_queue_name>N" queues configured in CUPS
 *
 *   schedule(image_path, copies)
 *     1. acquire PrinterDriver::ScopedLock (serializes multi-step CUPS work)
 *     2. one device scan (getPrinterList); check every queue against it
 *        (unplugged, paused/stopped, or rejecting queues are skipped)
 *     3. distribute(copies) among *online* queues only, least-loaded first
 *     4. submit 1-copy jobs per copy assigned to each online queue; if a
 *        submission fails, roll remaining copies into the next online queue
 *        (wrapping once).
 */

PrintScheduler::Backend PrintScheduler::defaultBackend() {
  Backend b;
  b.listQueues = [](std::vector<PrinterDriver::QueueInfo>& queues) {
    return PrinterDriver::listPrinterQueue(queues);
  };
  b.listDevices = [](std::vector<PrinterDriver::DeviceInfo>& devices) {
    return PrinterDriver::getPrinterList(devices);
  };
  b.checkStatus = [](const PrinterDriver&                         printer,
                     const std::vector<PrinterDriver::DeviceInfo>& devices) {
    return printer.checkStatus(devices);
  };
  b.getPendingCopies = [](const PrinterDriver& printer) {
    return printer.getPendingCopyCount();
  };
  b.getPendingJobs = [](const PrinterDriver& printer) {
    return printer.getPendingJobCount();
  };
  b.getCompletedJobs = [](const PrinterDriver& printer) {
    return printer.getCompletedJobCount();
  };
  b.submitJob = [](PrinterDriver& printer, const std::string& image_path,
                   const std::string& job_name, int copies) {
    return printer.submitPrintJob(image_path, job_name, copies);
  };
  b.lastError = []() { return PrinterDriver::lastError(); };
  return b;
}

PrintScheduler::PrintScheduler() : PrintScheduler(defaultBackend()) {}

PrintScheduler::PrintScheduler(Backend backend)
    : backend_(std::move(backend)) {
  discoverQueues();
}

void PrintScheduler::discoverQueues() {
  PrinterDriver::ScopedLock lock;
  printers_.clear();

  std::vector<PrinterDriver::QueueInfo> queues;
  if (!backend_.listQueues(queues)) {
    logger::error("Failed to list CUPS print queues during initialization: " +
                  backend_.lastError());
    return;
  }

  for (const auto& q : queues) {
    int number = parseQueueNumber(q.name);
    if (number < 0) continue;  // not one of ours
    printers_.emplace_back(number);
  }

  // Stable order: defines "next queue" and tie-breaks equal loads.
  std::sort(printers_.begin(), printers_.end(),
            [](const PrinterDriver& a, const PrinterDriver& b) {
              return a.queueNumber() < b.queueNumber();
            });

  if (printers_.empty()) {
    logger::warn("No standard print queues (" +
                 std::string(printer_queue_name) +
                 "N) found during initialization");
  } else {
    std::ostringstream oss;
    oss << "Discovered " << printers_.size() << " print queue(s): ";
    for (size_t i = 0; i < printers_.size(); ++i) {
      if (i > 0) oss << ", ";
      oss << printers_[i].queueName();
    }
    logger::info(oss.str());
  }
}

std::string PrintScheduler::makeJobName() {
  std::time_t now = std::time(nullptr);
  std::tm     tm_buf{};
  localtime_r(&now, &tm_buf);
  char buf[32];
  std::strftime(buf, sizeof(buf), "print-job-%Y%m%d-%H%M%S", &tm_buf);
  return std::string(buf);
}

PrintScheduler::ScheduleResult PrintScheduler::schedule(
    const std::string& image_path, int copies) {
  PrinterDriver::ScopedLock lock;

  ScheduleResult result;
  result.requested_copies = copies;

  if (copies <= 0) {
    result.error = "Invalid number of copies";
    return result;
  }

  if (printers_.empty()) {
    result.unplaced_copies = copies;
    result.error           = "No print queues configured";
    logger::error(result.error);
    return result;
  }

  // Single device scan for this request; every queue is checked against it.
  std::vector<PrinterDriver::DeviceInfo> devices;
  if (!backend_.listDevices(devices)) {
    result.unplaced_copies = copies;
    result.error           = "CUPS device scan failed: " + backend_.lastError();
    logger::error(result.error);
    return result;
  }

  std::vector<size_t> online;  // indices into printers_, in queue order
  for (size_t i = 0; i < printers_.size(); ++i) {
    PrinterDriver::Status status = backend_.checkStatus(printers_[i], devices);
    if (PrinterDriver::isAvailable(status)) {
      online.push_back(i);
    } else {
      std::string reason = PrinterDriver::statusToString(status);
      if (status == PrinterDriver::Status::Error ||
          status == PrinterDriver::Status::NotFound) {
        reason += " (" + backend_.lastError() + ")";
      }
      logger::warn("Skipping queue " + printers_[i].queueName() + ": " +
                   reason);
    }
  }

  if (online.empty()) {
    result.unplaced_copies = copies;
    result.error           = "No printers online";
    logger::error(result.error);
    return result;
  }

  const size_t      n        = online.size();
  std::vector<int>  split    = distribute(online, copies);
  std::vector<bool> failed(n, false);
  const std::string job_name = makeJobName();

  // Two passes: the first submits the planned split, the second only carries
  // copies from a failed tail queue back around to the front.
  int carry = 0;
  for (size_t step = 0; step < 2 * n; ++step) {
    const size_t k     = step % n;
    const int    share = (step < n ? split[k] : 0) + carry;
    carry              = 0;
    if (share == 0) continue;

    if (failed[k]) {
      carry = share;
      continue;
    }

    PrinterDriver& printer = printers_[online[k]];
    for (int c = 0; c < share; ++c) {
      int job_id = backend_.submitJob(printer, image_path, job_name, 1);

      if (job_id < 0) {
        const int remaining = share - c;
        logger::error("Failed to submit 1 copy to " + printer.queueName() +
                      " (" + std::to_string(remaining) +
                      " remaining): " + backend_.lastError());
        failed[k] = true;  // don't try this queue again this round
        carry     = remaining;
        break;
      }

      logger::info("Submitted job " + std::to_string(job_id) + " (" + job_name +
                   ") to " + printer.queueName() + " for 1 copy");
      result.assignments.push_back({printer.queueNumber(), 1, job_id});
      result.submitted_copies += 1;
    }
  }

  result.unplaced_copies = carry;
  if (carry > 0) {
    result.error = result.assignments.empty()
                       ? "All online printers rejected the print job"
                       : "Partial failure: some copies could not be scheduled";
    logger::error(result.error + " (unplaced=" +
                  std::to_string(result.unplaced_copies) + "/" +
                  std::to_string(copies) + ", image_path=" + image_path + ")");
  }

  return result;
}

PrintScheduler::StatusResult PrintScheduler::getStatus() const {
  PrinterDriver::ScopedLock lock;

  StatusResult result;
  if (printers_.empty()) {
    return result;
  }

  std::vector<PrinterDriver::DeviceInfo> devices;
  if (!backend_.listDevices(devices)) {
    result.error = "CUPS device scan failed: " + backend_.lastError();
    logger::error(result.error);
    return result;
  }

  result.queues.reserve(printers_.size());
  for (const auto& printer : printers_) {
    QueueStatus qs;
    qs.queue_name     = printer.queueName();
    qs.queue_number   = printer.queueNumber();
    qs.status         = backend_.checkStatus(printer, devices);
    qs.pending_jobs   = backend_.getPendingJobs ? backend_.getPendingJobs(printer) : -1;
    qs.completed_jobs = backend_.getCompletedJobs ? backend_.getCompletedJobs(printer) : -1;

    if (qs.pending_jobs > 0) {
      result.total_pending_jobs += qs.pending_jobs;
    }
    if (qs.completed_jobs > 0) {
      result.total_completed_jobs += qs.completed_jobs;
    }
    result.queues.push_back(std::move(qs));
  }

  return result;
}

std::vector<int> PrintScheduler::distribute(const std::vector<size_t>& targets,
                                            int copies) const {
  // Greedy: hand out one copy at a time to the target with the lowest
  // (existing load + copies already assigned in this round).
  std::vector<int> load(targets.size());
  std::vector<int> split(targets.size(), 0);

  for (size_t k = 0; k < targets.size(); ++k) {
    load[k] = std::max(0, currentLoad(printers_[targets[k]]));
  }

  for (int c = 0; c < copies; ++c) {
    size_t best = std::min_element(load.begin(), load.end()) - load.begin();
    ++split[best];
    ++load[best];
  }

  return split;
}

int PrintScheduler::currentLoad(const PrinterDriver& printer) const {
  int pending = backend_.getPendingCopies(printer);
  if (pending < 0) {
    logger::warn("Failed to query pending copy count for " +
                 printer.queueName() + ": " + backend_.lastError());
    return 0;
  }
  return pending;
}

int PrintScheduler::parseQueueNumber(const std::string& queue_name) {
  const std::string_view prefix = printer_queue_name;
  if (queue_name.size() <= prefix.size() ||
      queue_name.compare(0, prefix.size(), prefix) != 0) {
    return -1;
  }

  const std::string suffix = queue_name.substr(prefix.size());
  if (!std::all_of(suffix.begin(), suffix.end(),
                   [](unsigned char c) { return std::isdigit(c) != 0; })) {
    return -1;
  }

  try {
    return std::stoi(suffix);
  } catch (const std::exception&) {
    return -1;
  }
}
