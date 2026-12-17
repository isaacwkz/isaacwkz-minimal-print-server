#include "http-server.h"

#include <httplib.h>

#include <chrono>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <utility>

#include "common.h"
#include "image-handler.h"
#include "logger.h"

namespace {

std::string makePrintId() {
  auto        now    = std::chrono::system_clock::now();
  std::time_t now_t  = std::chrono::system_clock::to_time_t(now);
  auto        millis = std::chrono::duration_cast<std::chrono::milliseconds>(
                    now.time_since_epoch())
                    .count() %
                1000;

  std::tm tm_buf{};
  localtime_r(&now_t, &tm_buf);

  char date_buf[24];
  std::strftime(date_buf, sizeof(date_buf), "%Y%m%d-%H%M%S", &tm_buf);

  char full_buf[32];
  std::snprintf(full_buf, sizeof(full_buf), "%s-%03lld", date_buf,
                static_cast<long long>(millis));
  return std::string(full_buf);
}

std::string makeErrorJson(const std::string& message) {
  nlohmann::json body = {
      {"status", "error"},
      {"error", message},
  };
  return body.dump() + "\n";
}

std::string buildPrintResponseJson(
    const std::string& image_path, const PrintScheduler::ScheduleResult& sched) {
  nlohmann::json jobs = nlohmann::json::array();
  for (const auto& a : sched.assignments) {
    jobs.push_back({
        {"queue", PrinterDriver::queueNameFor(a.queue_number)},
        {"queue_number", a.queue_number},
        {"copies", a.copies},
        {"job_id", a.job_id},
    });
  }

  nlohmann::json body = {
      {"status", sched.ok() ? "ok" : "error"},
      {"image_path", image_path},
      {"requested_copies", sched.requested_copies},
      {"submitted_copies", sched.submitted_copies},
      {"remaining_copies", sched.unplaced_copies},
      {"jobs", std::move(jobs)},
  };
  if (!sched.error.empty()) {
    body["error"] = sched.error;
  }
  return body.dump() + "\n";
}

std::string buildStatusResponseJson(
    const PrintScheduler::StatusResult& status_res) {
  nlohmann::json queues = nlohmann::json::array();
  for (const auto& q : status_res.queues) {
    queues.push_back({
        {"queue", q.queue_name},
        {"queue_number", q.queue_number},
        {"status", PrinterDriver::statusToString(q.status)},
        {"pending_jobs", q.pending_jobs},
        {"completed_jobs", q.completed_jobs},
    });
  }

  nlohmann::json body = {
      {"status", status_res.ok() ? "ok" : "error"},
      {"pending_jobs", status_res.total_pending_jobs},
      {"completed_jobs", status_res.total_completed_jobs},
      {"queues", std::move(queues)},
  };
  if (!status_res.error.empty()) {
    body["error"] = status_res.error;
  }
  return body.dump() + "\n";
}

}  // namespace

HttpServer::HttpServer(std::string file_path, PrintCallback on_print,
                       StatusCallback on_status)
    : svr_(std::make_unique<httplib::Server>()),
      file_path_(std::move(file_path)),
      on_print_(std::move(on_print)),
      on_status_(std::move(on_status)) {
  configureServer();
  registerRoutes();
}

HttpServer::~HttpServer() = default;

bool HttpServer::saveUploadedFile(const std::string& print_id,
                                  const std::string& image_data, int copies,
                                  const std::string& name,
                                  std::string&       out_image_path) const {
  std::string     base_path = file_path_ + "/" + print_id;
  std::string     save_path;
  std::error_code ec;

  for (int suffix = 0; suffix < 1000; ++suffix) {
    std::string candidate =
        suffix == 0 ? base_path : base_path + "-" + std::to_string(suffix);
    if (std::filesystem::create_directories(candidate, ec)) {
      save_path = std::move(candidate);
      break;
    }
    if (ec) {
      logger::error("Failed to create directory " + candidate + ": " +
                    ec.message());
      return false;
    }
  }

  if (save_path.empty()) {
    logger::error("Failed to allocate unique print directory for " + base_path);
    return false;
  }

  auto          image_full_path = save_path + "/" + std::string(image_filename);
  std::ofstream out_image_file(image_full_path, std::ios::binary);
  if (!out_image_file.is_open()) {
    logger::error("Failed to open file for writing: " + image_full_path);
    return false;
  }
  out_image_file.write(image_data.data(), image_data.size());
  if (!out_image_file.good()) {
    logger::error("Failed to write image file: " + image_full_path);
    return false;
  }

  auto config_path = save_path + "/" + std::string(print_config_filename);
  std::ofstream out_print_job_file(config_path, std::ios::binary);
  if (!out_print_job_file.is_open()) {
    logger::error("Failed to open file for writing: " + config_path);
    return false;
  }
  nlohmann::json print_job = {
      {"copies", copies},
      {"name", name},
  };
  out_print_job_file << print_job.dump(2) << "\n";
  if (!out_print_job_file.good()) {
    logger::error("Failed to write print config file: " + config_path);
    return false;
  }

  out_image_path = image_full_path;
  return true;
}

void HttpServer::handlePrintRequest(const httplib::Request& req,
                                    httplib::Response&      res) const {
  bool is_valid  = false;
  auto file      = req.form.get_file(form_image_field.data());
  auto file_size = file.content.size();
  int  copies    = 0;

  if (file_size == 0) {
    logger::warn("Rejected print request: no file uploaded");
    res.status = 400;
    res.set_content(makeErrorJson("No file uploaded"), "application/json");
    return;
  }

  if (file_size > max_image_upload_bytes) {
    logger::warn("Rejected print request: file too large (" +
                 std::to_string(file_size) + " bytes)");
    res.status = 413;
    res.set_content(makeErrorJson("Uploaded file exceeds maximum size"),
                    "application/json");
    return;
  }

  if (!checkImageDimensions(file.content.data(), static_cast<int>(file_size),
                            &is_valid)) {
    logger::warn("Rejected print request: unable to parse image");
    res.status = 400;
    res.set_content(makeErrorJson("Unable to parse image"), "application/json");
    return;
  }

  if (!is_valid) {
    logger::warn("Rejected print request: invalid image dimensions");
    res.status = 400;
    res.set_content(makeErrorJson("Invalid image dimensions"),
                    "application/json");
    return;
  }

  try {
    std::string copies_str = req.form.get_field(form_copies_field.data());
    size_t      pos        = 0;
    copies                 = std::stoi(copies_str, &pos);
    if (pos != copies_str.size() || copies <= 0) {
      logger::warn("Rejected print request: invalid number of copies '" +
                   copies_str + "'");
      res.status = 400;
      res.set_content(makeErrorJson("Invalid number of copies"),
                      "application/json");
      return;
    }
  } catch (const std::exception&) {
    logger::warn("Rejected print request: missing or non-numeric copies field");
    res.status = 400;
    res.set_content(makeErrorJson("Invalid number of copies"),
                    "application/json");
    return;
  }

  std::string name;
  if (req.form.has_field(form_name_field.data())) {
    name = req.form.get_field(form_name_field.data());
  }

  std::string saved_image_path;
  if (!saveUploadedFile(makePrintId(), file.content, copies, name,
                        saved_image_path)) {
    res.status = 500;
    res.set_content(makeErrorJson("Failed to save print job"),
                    "application/json");
    return;
  }

  logger::info("Received print request: file=" + file.filename +
               ", size=" + std::to_string(file_size) +
               " bytes, copies=" + std::to_string(copies) +
               (name.empty() ? "" : ", name=" + name) +
               ", saved_path=" + saved_image_path);

  PrintScheduler::ScheduleResult sched;
  if (!on_print_) {
    sched.requested_copies = copies;
    sched.unplaced_copies  = copies;
    sched.error            = "Print scheduler not configured";
  } else {
    sched = on_print_(saved_image_path, copies);
  }

  if (sched.ok()) {
    res.status = 200;
    logger::info("Scheduled " + std::to_string(sched.submitted_copies) +
                 " copy/copies across " +
                 std::to_string(sched.assignments.size()) + " queue(s)");
  } else {
    res.status = 503;
    logger::error("Print scheduling failed: " + sched.error +
                  " (image_path=" + saved_image_path + ", remaining_copies=" +
                  std::to_string(sched.unplaced_copies) + ")");
  }

  res.set_content(buildPrintResponseJson(saved_image_path, sched),
                  "application/json");
}

void HttpServer::handleStatusRequest(const httplib::Request& /*req*/,
                                     httplib::Response& res) const {
  PrintScheduler::StatusResult status_res;
  if (on_status_) {
    status_res = on_status_();
  }

  if (status_res.ok()) {
    res.status = 200;
  } else {
    res.status = 503;
    logger::error("Status query failed: " + status_res.error);
  }

  res.set_content(buildStatusResponseJson(status_res), "application/json");
}

void HttpServer::configureServer() {
  svr_->set_read_timeout(30, 0);
  svr_->set_write_timeout(15, 0);
  svr_->set_payload_max_length(max_image_upload_bytes + 64 * 1024);
}

void HttpServer::registerRoutes() {
  svr_->Get(status_endpoint.data(),
            [this](const httplib::Request& req, httplib::Response& res) {
              handleStatusRequest(req, res);
            });

  svr_->Post(print_endpoint.data(),
             [this](const httplib::Request& req, httplib::Response& res) {
               handlePrintRequest(req, res);
             });
}

bool HttpServer::run(int port) {
  logger::info("Starting HTTP server on 0.0.0.0:" + std::to_string(port));
  bool ok = svr_->listen("0.0.0.0", port);
  if (!ok) {
    logger::error("HTTP server failed to listen on 0.0.0.0:" +
                  std::to_string(port));
  } else {
    logger::info("HTTP server stopped");
  }
  return ok;
}

int HttpServer::bindToAnyPort(const std::string& host) {
  return svr_->bind_to_any_port(host);
}

bool HttpServer::listenAfterBind() {
  logger::info("Starting HTTP server on bound socket");
  bool ok = svr_->listen_after_bind();
  if (!ok) {
    logger::error("HTTP server failed while listening on bound socket");
  } else {
    logger::info("HTTP server stopped");
  }
  return ok;
}

void HttpServer::waitUntilReady() const { svr_->wait_until_ready(); }

void HttpServer::stop() { svr_->stop(); }
