#include <catch2/catch_test_macros.hpp>
#include <map>
#include <regex>
#include <string>
#include <vector>

#include "print-scheduler.h"

namespace {

struct SubmittedJob {
  int         queue_number;
  std::string image_path;
  std::string job_name;
  int         copies;
  int         job_id;
};

struct QueueBehavior {
  PrinterDriver::Status status         = PrinterDriver::Status::Online;
  int                   pending_copies = 0;
  bool                  fail_submit    = false;
  int                   fail_on_call   = 0;  // if > 0, fail on that 1-based call
  int                   pending_jobs   = 0;
  int                   completed_jobs = 0;
};

struct FakePrinterBackend {
  std::vector<PrinterDriver::QueueInfo>  queues;
  std::vector<PrinterDriver::DeviceInfo> devices;
  std::map<int, QueueBehavior>           behaviors;

  bool        fail_list_queues  = false;
  bool        fail_list_devices = false;
  std::string last_error        = "simulated CUPS error";

  int list_queues_calls  = 0;
  int list_devices_calls = 0;
  int next_job_id        = 100;

  std::map<int, int>        submit_attempts;
  std::vector<SubmittedJob> submitted;

  void addQueue(int queue_number, QueueBehavior behavior = {}) {
    PrinterDriver::QueueInfo q;
    q.name       = PrinterDriver::queueNameFor(queue_number);
    q.device_uri = "gutenprint53+usb://canon/" + std::to_string(queue_number);
    queues.push_back(q);
    behaviors[queue_number] = behavior;
  }

  PrintScheduler::Backend makeBackend() {
    PrintScheduler::Backend b;
    b.listQueues = [this](std::vector<PrinterDriver::QueueInfo>& out) {
      ++list_queues_calls;
      if (fail_list_queues) return false;
      out = queues;
      return true;
    };
    b.listDevices = [this](std::vector<PrinterDriver::DeviceInfo>& out) {
      ++list_devices_calls;
      if (fail_list_devices) return false;
      out = devices;
      return true;
    };
    b.checkStatus = [this](const PrinterDriver& printer,
                           const std::vector<PrinterDriver::DeviceInfo>&) {
      auto it = behaviors.find(printer.queueNumber());
      return it != behaviors.end() ? it->second.status
                                   : PrinterDriver::Status::NotFound;
    };
    b.getPendingCopies = [this](const PrinterDriver& printer) {
      auto it = behaviors.find(printer.queueNumber());
      return it != behaviors.end() ? it->second.pending_copies : 0;
    };
    b.getPendingJobs = [this](const PrinterDriver& printer) {
      auto it = behaviors.find(printer.queueNumber());
      return it != behaviors.end() ? it->second.pending_jobs : 0;
    };
    b.getCompletedJobs = [this](const PrinterDriver& printer) {
      auto it = behaviors.find(printer.queueNumber());
      return it != behaviors.end() ? it->second.completed_jobs : 0;
    };
    b.submitJob = [this](PrinterDriver& printer, const std::string& image_path,
                         const std::string& job_name, int copies) {
      int  qnum    = printer.queueNumber();
      int  attempt = ++submit_attempts[qnum];
      auto it      = behaviors.find(qnum);
      if (it != behaviors.end()) {
        if (it->second.fail_submit || (it->second.fail_on_call > 0 &&
                                       attempt == it->second.fail_on_call)) {
          return -1;
        }
      }
      int job_id = next_job_id++;
      submitted.push_back({qnum, image_path, job_name, copies, job_id});
      return job_id;
    };
    b.lastError = [this]() { return last_error; };
    return b;
  }
};

std::map<int, int> copiesPerQueue(const PrintScheduler::ScheduleResult& res) {
  std::map<int, int> totals;
  for (const auto& a : res.assignments) {
    CHECK(a.copies == 1);
    totals[a.queue_number] += a.copies;
  }
  return totals;
}

bool allSubmittedSingleCopy(const FakePrinterBackend& fake) {
  for (const auto& job : fake.submitted) {
    if (job.copies != 1) return false;
  }
  return true;
}

}  // namespace

TEST_CASE("Queue discovery filters non-standard names and sorts numerically",
          "[PrintScheduler][discovery]") {
  FakePrinterBackend fake;
  fake.queues.push_back({"other-printer", "usb://x", "", false});
  fake.queues.push_back({"print-queue-", "usb://x", "", false});
  fake.queues.push_back({"print-queue-abc", "usb://x", "", false});
  fake.queues.push_back({"print-queue--1", "usb://x", "", false});
  fake.addQueue(10);
  fake.addQueue(2);
  fake.addQueue(1);

  PrintScheduler scheduler(fake.makeBackend());

  REQUIRE(fake.list_queues_calls == 1);
  REQUIRE(scheduler.printers().size() == 3);
  CHECK(scheduler.printers()[0].queueNumber() == 1);
  CHECK(scheduler.printers()[1].queueNumber() == 2);
  CHECK(scheduler.printers()[2].queueNumber() == 10);

  SECTION("queues are discovered only once at construction") {
    fake.addQueue(3);
    auto res = scheduler.schedule("/tmp/img.png", 3);
    REQUIRE(res.ok());
    CHECK(fake.list_queues_calls == 1);
    REQUIRE(res.assignments.size() == 3);
  }
}

TEST_CASE("Discovery failure leaves zero configured queues",
          "[PrintScheduler][discovery]") {
  FakePrinterBackend fake;
  fake.fail_list_queues = true;
  fake.addQueue(1);

  PrintScheduler scheduler(fake.makeBackend());
  REQUIRE(scheduler.printers().empty());

  auto res = scheduler.schedule("/tmp/img.png", 3);
  CHECK_FALSE(res.ok());
  CHECK(res.requested_copies == 3);
  CHECK(res.submitted_copies == 0);
  CHECK(res.unplaced_copies == 3);
  CHECK(res.error == "No print queues configured");
  CHECK(fake.list_devices_calls == 0);
}

TEST_CASE("Invalid copy counts fail immediately without scanning devices",
          "[PrintScheduler][validation]") {
  FakePrinterBackend fake;
  fake.addQueue(1);
  PrintScheduler scheduler(fake.makeBackend());

  SECTION("zero copies") {
    auto res = scheduler.schedule("/tmp/img.png", 0);
    CHECK_FALSE(res.ok());
    CHECK(res.requested_copies == 0);
    CHECK(res.unplaced_copies == 0);
    CHECK(res.error == "Invalid number of copies");
    CHECK(fake.list_devices_calls == 0);
  }

  SECTION("negative copies") {
    auto res = scheduler.schedule("/tmp/img.png", -5);
    CHECK_FALSE(res.ok());
    CHECK(res.requested_copies == -5);
    CHECK(res.error == "Invalid number of copies");
    CHECK(fake.list_devices_calls == 0);
  }
}

TEST_CASE("Device scan failure aborts scheduling and surfaces CUPS error",
          "[PrintScheduler][scan]") {
  FakePrinterBackend fake;
  fake.addQueue(1);
  fake.addQueue(2);
  fake.fail_list_devices = true;
  fake.last_error        = "USB enumeration timed out";

  PrintScheduler scheduler(fake.makeBackend());
  auto           res = scheduler.schedule("/tmp/img.png", 4);

  CHECK(fake.list_devices_calls == 1);
  CHECK_FALSE(res.ok());
  CHECK(res.submitted_copies == 0);
  CHECK(res.unplaced_copies == 4);
  CHECK(res.error == "CUPS device scan failed: USB enumeration timed out");
  CHECK(fake.submitted.empty());
}

TEST_CASE("Scheduler performs exactly one device scan per request",
          "[PrintScheduler][scan]") {
  FakePrinterBackend fake;
  fake.addQueue(1);
  fake.addQueue(2);
  fake.addQueue(3);

  PrintScheduler scheduler(fake.makeBackend());
  REQUIRE(scheduler.schedule("/tmp/a.png", 2).ok());
  REQUIRE(scheduler.schedule("/tmp/b.png", 3).ok());

  CHECK(fake.list_devices_calls == 2);
}

TEST_CASE("Unavailable queues are skipped and remaining queues share the load",
          "[PrintScheduler][status]") {
  FakePrinterBackend fake;
  fake.addQueue(1, {PrinterDriver::Status::Online, 0});
  fake.addQueue(2, {PrinterDriver::Status::Unplugged, 0});
  fake.addQueue(3, {PrinterDriver::Status::Paused, 0});
  fake.addQueue(4, {PrinterDriver::Status::RejectingJobs, 0});
  fake.addQueue(5, {PrinterDriver::Status::NotFound, 0});
  fake.addQueue(6, {PrinterDriver::Status::Error, 0});
  fake.addQueue(7, {PrinterDriver::Status::Online, 0});

  PrintScheduler scheduler(fake.makeBackend());
  auto           res = scheduler.schedule("/tmp/img.png", 5);

  REQUIRE(res.ok());
  CHECK(res.submitted_copies == 5);
  CHECK(res.unplaced_copies == 0);
  REQUIRE(res.assignments.size() == 5);
  CHECK(allSubmittedSingleCopy(fake));
  auto counts = copiesPerQueue(res);
  CHECK(counts.size() == 2);
  CHECK(counts[1] == 3);
  CHECK(counts[7] == 2);
}

TEST_CASE("All queues offline returns No printers online",
          "[PrintScheduler][status]") {
  FakePrinterBackend fake;
  fake.addQueue(1, {PrinterDriver::Status::Unplugged, 0});
  fake.addQueue(2, {PrinterDriver::Status::Paused, 0});

  PrintScheduler scheduler(fake.makeBackend());
  auto           res = scheduler.schedule("/tmp/img.png", 2);

  CHECK_FALSE(res.ok());
  CHECK(res.submitted_copies == 0);
  CHECK(res.unplaced_copies == 2);
  CHECK(res.error == "No printers online");
  CHECK(res.assignments.empty());
}

TEST_CASE("Load balancing distributes copies by pending copy count",
          "[PrintScheduler][balance]") {
  SECTION("even split across idle queues") {
    FakePrinterBackend fake;
    fake.addQueue(1, {PrinterDriver::Status::Online, 0});
    fake.addQueue(2, {PrinterDriver::Status::Online, 0});
    fake.addQueue(3, {PrinterDriver::Status::Online, 0});

    PrintScheduler scheduler(fake.makeBackend());
    auto           res = scheduler.schedule("/tmp/img.png", 7);

    REQUIRE(res.ok());
    REQUIRE(res.assignments.size() == 7);
    CHECK(allSubmittedSingleCopy(fake));
    auto counts = copiesPerQueue(res);
    CHECK(counts[1] == 3);
    CHECK(counts[2] == 2);
    CHECK(counts[3] == 2);
  }

  SECTION("busier queue is skipped until lighter queue catches up") {
    FakePrinterBackend fake;
    fake.addQueue(1, {PrinterDriver::Status::Online, 5});
    fake.addQueue(2, {PrinterDriver::Status::Online, 0});

    PrintScheduler scheduler(fake.makeBackend());

    auto res1 = scheduler.schedule("/tmp/a.png", 4);
    REQUIRE(res1.ok());
    REQUIRE(res1.assignments.size() == 4);
    CHECK(allSubmittedSingleCopy(fake));
    auto counts1 = copiesPerQueue(res1);
    CHECK(counts1.size() == 1);
    CHECK(counts1[2] == 4);

    auto res2 = scheduler.schedule("/tmp/b.png", 7);
    REQUIRE(res2.ok());
    REQUIRE(res2.assignments.size() == 7);
    CHECK(allSubmittedSingleCopy(fake));
    auto counts2 = copiesPerQueue(res2);
    CHECK(counts2.size() == 2);
    CHECK(counts2[1] == 1);
    CHECK(counts2[2] == 6);
  }

  SECTION("actively printing queue remains available for scheduling") {
    FakePrinterBackend fake;
    fake.addQueue(1, {PrinterDriver::Status::Printing, 2});
    fake.addQueue(2, {PrinterDriver::Status::Online, 0});

    PrintScheduler scheduler(fake.makeBackend());
    auto           res = scheduler.schedule("/tmp/img.png", 4);

    REQUIRE(res.ok());
    REQUIRE(res.assignments.size() == 4);
    CHECK(allSubmittedSingleCopy(fake));
    auto counts = copiesPerQueue(res);
    CHECK(counts[1] == 1);
    CHECK(counts[2] == 3);
  }

  SECTION("pending copy query error (-1) falls back cleanly to zero load") {
    FakePrinterBackend fake;
    fake.addQueue(1, {PrinterDriver::Status::Online, -1});
    fake.addQueue(2, {PrinterDriver::Status::Online, 2});

    PrintScheduler scheduler(fake.makeBackend());
    auto           res = scheduler.schedule("/tmp/img.png", 2);

    REQUIRE(res.ok());
    REQUIRE(res.assignments.size() == 2);
    CHECK(allSubmittedSingleCopy(fake));
    auto counts = copiesPerQueue(res);
    CHECK(counts.size() == 1);
    CHECK(counts[1] == 2);
  }
}

TEST_CASE("Submission failures roll over to remaining online queues",
          "[PrintScheduler][rollover]") {
  SECTION("mid-queue failure rolls forward to next online queue") {
    FakePrinterBackend fake;
    fake.addQueue(1, {PrinterDriver::Status::Online, 0, false});
    fake.addQueue(2, {PrinterDriver::Status::Online, 0, true});
    fake.addQueue(3, {PrinterDriver::Status::Online, 0, false});

    PrintScheduler scheduler(fake.makeBackend());
    auto           res = scheduler.schedule("/tmp/img.png", 6);

    REQUIRE(res.ok());
    CHECK(res.submitted_copies == 6);
    CHECK(res.unplaced_copies == 0);
    REQUIRE(res.assignments.size() == 6);
    CHECK(allSubmittedSingleCopy(fake));
    auto counts = copiesPerQueue(res);
    CHECK(counts.size() == 2);
    CHECK(counts[1] == 2);
    CHECK(counts[3] == 4);
  }

  SECTION("mid-share failure rolls remaining copies forward") {
    FakePrinterBackend fake;
    QueueBehavior      q1;
    q1.fail_on_call = 2;  // 1st copy succeeds, 2nd fails -> 2 remaining to Q2
    fake.addQueue(1, q1);
    fake.addQueue(2, {PrinterDriver::Status::Online, 0, false});

    PrintScheduler scheduler(fake.makeBackend());
    auto           res = scheduler.schedule("/tmp/img.png", 6);

    REQUIRE(res.ok());
    CHECK(res.submitted_copies == 6);
    CHECK(res.unplaced_copies == 0);
    REQUIRE(res.assignments.size() == 6);
    CHECK(allSubmittedSingleCopy(fake));
    auto counts = copiesPerQueue(res);
    CHECK(counts.size() == 2);
    CHECK(counts[1] == 1);
    CHECK(counts[2] == 5);
  }

  SECTION("tail-queue failure wraps around to first online queue") {
    FakePrinterBackend fake;
    fake.addQueue(1, {PrinterDriver::Status::Online, 0, false});
    fake.addQueue(2, {PrinterDriver::Status::Online, 0, true});

    PrintScheduler scheduler(fake.makeBackend());
    auto           res = scheduler.schedule("/tmp/img.png", 4);

    REQUIRE(res.ok());
    CHECK(res.submitted_copies == 4);
    CHECK(res.unplaced_copies == 0);
    REQUIRE(res.assignments.size() == 4);
    CHECK(allSubmittedSingleCopy(fake));
    auto counts = copiesPerQueue(res);
    CHECK(counts.size() == 1);
    CHECK(counts[1] == 4);
  }

  SECTION("all online queues rejecting fails cleanly") {
    FakePrinterBackend fake;
    fake.addQueue(1, {PrinterDriver::Status::Online, 0, true});
    fake.addQueue(2, {PrinterDriver::Status::Online, 0, true});

    PrintScheduler scheduler(fake.makeBackend());
    auto           res = scheduler.schedule("/tmp/img.png", 5);

    CHECK_FALSE(res.ok());
    CHECK(res.submitted_copies == 0);
    CHECK(res.unplaced_copies == 5);
    CHECK(res.error == "All online printers rejected the print job");
    CHECK(res.assignments.empty());
  }

  SECTION("partial failure reports both submitted and unplaced copies") {
    FakePrinterBackend fake;
    // Queue 1 succeeds on first pass (2 copies), fails on wrap-around; Queue 2
    // always fails.
    QueueBehavior q1;
    q1.fail_on_call = 3;
    fake.addQueue(1, q1);
    fake.addQueue(2, {PrinterDriver::Status::Online, 0, true});

    PrintScheduler scheduler(fake.makeBackend());
    auto           res = scheduler.schedule("/tmp/img.png", 4);

    CHECK_FALSE(res.ok());
    CHECK(res.requested_copies == 4);
    CHECK(res.submitted_copies == 2);
    CHECK(res.unplaced_copies == 2);
    CHECK(res.error == "Partial failure: some copies could not be scheduled");
    REQUIRE(res.assignments.size() == 2);
    CHECK(allSubmittedSingleCopy(fake));
    auto counts = copiesPerQueue(res);
    CHECK(counts.size() == 1);
    CHECK(counts[1] == 2);
  }
}

TEST_CASE("Submitted jobs use print-job-<timestamp> naming and pass image path",
          "[PrintScheduler][naming]") {
  FakePrinterBackend fake;
  fake.addQueue(1);
  fake.addQueue(2);

  PrintScheduler    scheduler(fake.makeBackend());
  const std::string path =
      "/mnt/sdcard/print-store/20261208-120000-001/image.png";
  auto res = scheduler.schedule(path, 2);

  REQUIRE(res.ok());
  REQUIRE(fake.submitted.size() == 2);

  const std::regex pattern("^print-job-[0-9]{8}-[0-9]{6}$");
  CHECK(std::regex_match(fake.submitted[0].job_name, pattern));
  CHECK(fake.submitted[0].job_name == fake.submitted[1].job_name);
  CHECK(fake.submitted[0].image_path == path);
  CHECK(fake.submitted[1].image_path == path);
}

TEST_CASE("getStatus reports queue statuses and job counts",
          "[PrintScheduler][status-report]") {
  SECTION("no configured queues") {
    FakePrinterBackend fake;
    PrintScheduler     scheduler(fake.makeBackend());

    auto res = scheduler.getStatus();
    CHECK(res.ok());
    CHECK(res.queues.empty());
    CHECK(res.total_pending_jobs == 0);
    CHECK(res.total_completed_jobs == 0);
    CHECK(fake.list_devices_calls == 0);
  }

  SECTION("reports mixed queue statuses and sums pending and completed jobs") {
    FakePrinterBackend fake;
    fake.addQueue(1, {PrinterDriver::Status::Online, 0, false, 0, 2, 10});
    fake.addQueue(2, {PrinterDriver::Status::Printing, 0, false, 0, 1, 7});
    fake.addQueue(3, {PrinterDriver::Status::Paused, 0, false, 0, 1, 5});
    fake.addQueue(4, {PrinterDriver::Status::Unplugged, 0, false, 0, 0, 3});

    PrintScheduler scheduler(fake.makeBackend());
    auto           res = scheduler.getStatus();

    REQUIRE(res.ok());
    CHECK(fake.list_devices_calls == 1);
    REQUIRE(res.queues.size() == 4);
    CHECK(res.total_pending_jobs == 4);
    CHECK(res.total_completed_jobs == 25);

    CHECK(res.queues[0].queue_name == "print-queue-1");
    CHECK(res.queues[0].queue_number == 1);
    CHECK(res.queues[0].status == PrinterDriver::Status::Online);
    CHECK(res.queues[0].pending_jobs == 2);
    CHECK(res.queues[0].completed_jobs == 10);

    CHECK(res.queues[1].queue_name == "print-queue-2");
    CHECK(res.queues[1].queue_number == 2);
    CHECK(res.queues[1].status == PrinterDriver::Status::Printing);
    CHECK(res.queues[1].pending_jobs == 1);
    CHECK(res.queues[1].completed_jobs == 7);

    CHECK(res.queues[2].queue_name == "print-queue-3");
    CHECK(res.queues[2].queue_number == 3);
    CHECK(res.queues[2].status == PrinterDriver::Status::Paused);
    CHECK(res.queues[2].pending_jobs == 1);
    CHECK(res.queues[2].completed_jobs == 5);

    CHECK(res.queues[3].queue_name == "print-queue-4");
    CHECK(res.queues[3].queue_number == 4);
    CHECK(res.queues[3].status == PrinterDriver::Status::Unplugged);
    CHECK(res.queues[3].pending_jobs == 0);
    CHECK(res.queues[3].completed_jobs == 3);
  }

  SECTION("device scan failure returns error") {
    FakePrinterBackend fake;
    fake.addQueue(1);
    fake.fail_list_devices = true;

    PrintScheduler scheduler(fake.makeBackend());
    auto           res = scheduler.getStatus();

    CHECK_FALSE(res.ok());
    CHECK(res.queues.empty());
    CHECK(res.error.find("CUPS device scan failed") != std::string::npos);
  }

  SECTION("negative job counts from query errors are preserved per queue and excluded from totals") {
    FakePrinterBackend fake;
    fake.addQueue(1, {PrinterDriver::Status::Online, 0, false, 0, -1, -1});
    fake.addQueue(2, {PrinterDriver::Status::Online, 0, false, 0, 2, 4});

    PrintScheduler scheduler(fake.makeBackend());
    auto           res = scheduler.getStatus();

    REQUIRE(res.ok());
    REQUIRE(res.queues.size() == 2);
    CHECK(res.queues[0].pending_jobs == -1);
    CHECK(res.queues[0].completed_jobs == -1);
    CHECK(res.queues[1].pending_jobs == 2);
    CHECK(res.queues[1].completed_jobs == 4);
    CHECK(res.total_pending_jobs == 2);
    CHECK(res.total_completed_jobs == 4);
  }
}
