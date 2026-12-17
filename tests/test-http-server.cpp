#include <httplib.h>

#include <atomic>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <nlohmann/json.hpp>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "common.h"
#include "http-server.h"

namespace {

class TempDir {
 public:
  TempDir() {
    auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    path_      = std::filesystem::temp_directory_path() /
                 ("http-server-utest-" + std::to_string(stamp));
    std::filesystem::create_directories(path_);
  }

  ~TempDir() {
    std::error_code ec;
    std::filesystem::remove_all(path_, ec);
  }

  TempDir(const TempDir&)            = delete;
  TempDir& operator=(const TempDir&) = delete;

  std::string                  pathString() const { return path_.string(); }
  const std::filesystem::path& path() const { return path_; }

 private:
  std::filesystem::path path_;
};

void appendUint32Be(std::string& out, uint32_t value) {
  out.push_back(static_cast<char>((value >> 24) & 0xFF));
  out.push_back(static_cast<char>((value >> 16) & 0xFF));
  out.push_back(static_cast<char>((value >> 8) & 0xFF));
  out.push_back(static_cast<char>(value & 0xFF));
}

// Builds a minimal PNG signature + IHDR chunk accepted by
// stbi_info_from_memory.
std::string makePngBytes(uint32_t width, uint32_t height,
                         size_t target_size = 0) {
  std::string png;
  png.reserve(target_size > 33 ? target_size : 33);

  // 8-byte PNG signature
  const unsigned char sig[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
  png.append(reinterpret_cast<const char*>(sig), sizeof(sig));

  // IHDR chunk: length (13), type ("IHDR"), 13-byte payload, 4-byte CRC
  appendUint32Be(png, 13);
  png.append("IHDR", 4);
  appendUint32Be(png, width);
  appendUint32Be(png, height);
  png.push_back(8);  // bit depth
  png.push_back(2);  // color type: RGB
  png.push_back(0);  // compression
  png.push_back(0);  // filter
  png.push_back(0);  // interlace
  appendUint32Be(png, 0);

  // Empty IDAT chunk header so stbi__parse_png_file(STBI__SCAN_header) stops
  // cleanly and reports dimensions.
  appendUint32Be(png, 0);
  png.append("IDAT", 4);
  appendUint32Be(png, 0);

  if (target_size > png.size()) {
    png.resize(target_size, '\0');
  }
  return png;
}

std::string readFileBytes(const std::filesystem::path& path) {
  std::ifstream in(path, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(in),
                     std::istreambuf_iterator<char>());
}

class RunningServer {
 public:
  RunningServer(std::string storage_path, HttpServer::PrintCallback on_print,
                HttpServer::StatusCallback on_status = {})
      : server_(std::move(storage_path), std::move(on_print),
                std::move(on_status)) {
    port_ = server_.bindToAnyPort("127.0.0.1");
    REQUIRE(port_ > 0);
    thread_ = std::thread([this]() { server_.listenAfterBind(); });
    server_.waitUntilReady();
  }

  ~RunningServer() {
    server_.stop();
    if (thread_.joinable()) {
      thread_.join();
    }
  }

  RunningServer(const RunningServer&)            = delete;
  RunningServer& operator=(const RunningServer&) = delete;

  httplib::Client makeClient() const {
    httplib::Client cli("127.0.0.1", port_);
    cli.set_read_timeout(10, 0);
    cli.set_write_timeout(10, 0);
    return cli;
  }

 private:
  HttpServer  server_;
  int         port_ = -1;
  std::thread thread_;
};

nlohmann::json parseJsonResponse(const httplib::Response& res) {
  CHECK(res.get_header_value("Content-Type") == "application/json");
  return nlohmann::json::parse(res.body);
}

}  // namespace

TEST_CASE("GET /status returns ok JSON", "[HttpServer][status]") {
  TempDir dir;

  SECTION("unset status callback returns ok with empty queues") {
    RunningServer srv(dir.pathString(), {});
    auto          cli = srv.makeClient();

    auto res = cli.Get(status_endpoint.data());
    REQUIRE(res);
    CHECK(res->status == 200);

    auto body = parseJsonResponse(*res);
    CHECK(body["status"] == "ok");
    CHECK(body["pending_jobs"] == 0);
    CHECK(body["completed_jobs"] == 0);
    CHECK(body["queues"].is_array());
    CHECK(body["queues"].empty());
    CHECK_FALSE(body.contains("error"));
  }

  SECTION("configured status callback reports queues and job counts") {
    RunningServer srv(dir.pathString(), {}, []() {
      PrintScheduler::StatusResult status;
      status.total_pending_jobs   = 4;
      status.total_completed_jobs = 19;
      status.queues               = {
          {"print-queue-1", 1, PrinterDriver::Status::Online, 2, 7},
          {"print-queue-2", 2, PrinterDriver::Status::Printing, 1, 7},
          {"print-queue-3", 3, PrinterDriver::Status::Paused, 1, 5},
      };
      return status;
    });
    auto cli = srv.makeClient();

    auto res = cli.Get(status_endpoint.data());
    REQUIRE(res);
    CHECK(res->status == 200);

    auto body = parseJsonResponse(*res);
    CHECK(body["status"] == "ok");
    CHECK(body["pending_jobs"] == 4);
    CHECK(body["completed_jobs"] == 19);
    REQUIRE(body["queues"].size() == 3);

    CHECK(body["queues"][0]["queue"] == "print-queue-1");
    CHECK(body["queues"][0]["queue_number"] == 1);
    CHECK(body["queues"][0]["status"] == "online");
    CHECK(body["queues"][0]["pending_jobs"] == 2);
    CHECK(body["queues"][0]["completed_jobs"] == 7);

    CHECK(body["queues"][1]["queue"] == "print-queue-2");
    CHECK(body["queues"][1]["queue_number"] == 2);
    CHECK(body["queues"][1]["status"] == "printing");
    CHECK(body["queues"][1]["pending_jobs"] == 1);
    CHECK(body["queues"][1]["completed_jobs"] == 7);

    CHECK(body["queues"][2]["queue"] == "print-queue-3");
    CHECK(body["queues"][2]["queue_number"] == 3);
    CHECK(body["queues"][2]["status"] == "queue paused/stopped");
    CHECK(body["queues"][2]["pending_jobs"] == 1);
    CHECK(body["queues"][2]["completed_jobs"] == 5);
  }

  SECTION("status query error returns 503 with error JSON") {
    RunningServer srv(dir.pathString(), {}, []() {
      PrintScheduler::StatusResult status;
      status.error = "CUPS device scan failed: timeout";
      return status;
    });
    auto cli = srv.makeClient();

    auto res = cli.Get(status_endpoint.data());
    REQUIRE(res);
    CHECK(res->status == 503);

    auto body = parseJsonResponse(*res);
    CHECK(body["status"] == "error");
    CHECK(body["error"] == "CUPS device scan failed: timeout");
    CHECK(body["queues"].is_array());
    CHECK(body["queues"].empty());
  }
}

TEST_CASE("POST /print rejects missing or empty image upload with 400",
          "[HttpServer][validation]") {
  TempDir          dir;
  std::atomic<int> calls{0};
  RunningServer    srv(dir.pathString(), [&](const std::string&, int) {
    ++calls;
    return PrintScheduler::ScheduleResult{};
  });
  auto             cli = srv.makeClient();

  SECTION("missing file field") {
    httplib::UploadFormDataItems items = {
        {form_copies_field.data(), "2", "", ""},
    };
    auto res = cli.Post(print_endpoint.data(), items);
    REQUIRE(res);
    CHECK(res->status == 400);
    auto body = parseJsonResponse(*res);
    CHECK(body["status"] == "error");
    CHECK(body["error"] == "No file uploaded");
  }

  SECTION("empty file content") {
    httplib::UploadFormDataItems items = {
        {form_image_field.data(), "", "image.png", "image/png"},
        {form_copies_field.data(), "2", "", ""},
    };
    auto res = cli.Post(print_endpoint.data(), items);
    REQUIRE(res);
    CHECK(res->status == 400);
    auto body = parseJsonResponse(*res);
    CHECK(body["status"] == "error");
    CHECK(body["error"] == "No file uploaded");
  }

  CHECK(calls.load() == 0);
}

TEST_CASE("POST /print rejects oversized upload over 5 MB with 413",
          "[HttpServer][validation]") {
  TempDir          dir;
  std::atomic<int> calls{0};
  RunningServer    srv(dir.pathString(), [&](const std::string&, int) {
    ++calls;
    return PrintScheduler::ScheduleResult{};
  });
  auto             cli = srv.makeClient();

  std::string big_png = makePngBytes(
      expected_image_width, expected_image_height, max_image_upload_bytes + 1);
  httplib::UploadFormDataItems items = {
      {form_image_field.data(), big_png, "image.png", "image/png"},
      {form_copies_field.data(), "1", "", ""},
  };

  auto res = cli.Post(print_endpoint.data(), items);
  REQUIRE(res);
  CHECK(res->status == 413);
  auto body = parseJsonResponse(*res);
  CHECK(body["status"] == "error");
  CHECK(body["error"] == "Uploaded file exceeds maximum size");
  CHECK(calls.load() == 0);
}

TEST_CASE("POST /print rejects unparseable image data with 400",
          "[HttpServer][validation]") {
  TempDir          dir;
  std::atomic<int> calls{0};
  RunningServer    srv(dir.pathString(), [&](const std::string&, int) {
    ++calls;
    return PrintScheduler::ScheduleResult{};
  });
  auto             cli = srv.makeClient();

  httplib::UploadFormDataItems items = {
      {form_image_field.data(), "not-a-valid-png", "image.png", "image/png"},
      {form_copies_field.data(), "1", "", ""},
  };

  auto res = cli.Post(print_endpoint.data(), items);
  REQUIRE(res);
  CHECK(res->status == 400);
  auto body = parseJsonResponse(*res);
  CHECK(body["status"] == "error");
  CHECK(body["error"] == "Unable to parse image");
  CHECK(calls.load() == 0);
}

TEST_CASE("POST /print rejects PNG with wrong dimensions with 400",
          "[HttpServer][validation]") {
  TempDir          dir;
  std::atomic<int> calls{0};
  RunningServer    srv(dir.pathString(), [&](const std::string&, int) {
    ++calls;
    return PrintScheduler::ScheduleResult{};
  });
  auto             cli = srv.makeClient();

  httplib::UploadFormDataItems items = {
      {form_image_field.data(), makePngBytes(800, 600), "image.png",
       "image/png"},
      {form_copies_field.data(), "1", "", ""},
  };

  auto res = cli.Post(print_endpoint.data(), items);
  REQUIRE(res);
  CHECK(res->status == 400);
  auto body = parseJsonResponse(*res);
  CHECK(body["status"] == "error");
  CHECK(body["error"] == "Invalid image dimensions");
  CHECK(calls.load() == 0);
}

TEST_CASE("POST /print rejects invalid copies field with 400",
          "[HttpServer][validation]") {
  TempDir          dir;
  std::atomic<int> calls{0};
  RunningServer    srv(dir.pathString(), [&](const std::string&, int) {
    ++calls;
    return PrintScheduler::ScheduleResult{};
  });
  auto             cli = srv.makeClient();
  const auto       valid_png =
      makePngBytes(expected_image_width, expected_image_height);

  SECTION("missing copies field") {
    httplib::UploadFormDataItems items = {
        {form_image_field.data(), valid_png, "image.png", "image/png"},
    };
    auto res = cli.Post(print_endpoint.data(), items);
    REQUIRE(res);
    CHECK(res->status == 400);
    auto body = parseJsonResponse(*res);
    CHECK(body["status"] == "error");
    CHECK(body["error"] == "Invalid number of copies");
  }

  const std::vector<std::string> bad_values = {"abc", "2x", "0", "-3"};
  for (const auto& bad : bad_values) {
    DYNAMIC_SECTION("copies=" << bad) {
      httplib::UploadFormDataItems items = {
          {form_image_field.data(), valid_png, "image.png", "image/png"},
          {form_copies_field.data(), bad, "", ""},
      };
      auto res = cli.Post(print_endpoint.data(), items);
      REQUIRE(res);
      CHECK(res->status == 400);
      auto body = parseJsonResponse(*res);
      CHECK(body["status"] == "error");
      CHECK(body["error"] == "Invalid number of copies");
    }
  }

  CHECK(calls.load() == 0);
}

TEST_CASE("POST /print returns 500 when saving job files fails",
          "[HttpServer][storage]") {
  TempDir dir;
  // Point storage path at a regular file so create_directories fails even
  // when tests run as root (e.g. inside Docker).
  const auto blocking_file = dir.path() / "not-a-directory";
  {
    std::ofstream out(blocking_file);
    out << "occupied";
  }

  std::atomic<int> calls{0};
  RunningServer    srv(blocking_file.string(), [&](const std::string&, int) {
    ++calls;
    return PrintScheduler::ScheduleResult{};
  });
  auto             cli = srv.makeClient();

  httplib::UploadFormDataItems items = {
      {form_image_field.data(),
       makePngBytes(expected_image_width, expected_image_height), "image.png",
       "image/png"},
      {form_copies_field.data(), "2", "", ""},
  };

  auto res = cli.Post(print_endpoint.data(), items);
  REQUIRE(res);
  CHECK(res->status == 500);
  auto body = parseJsonResponse(*res);
  CHECK(body["status"] == "error");
  CHECK(body["error"] == "Failed to save print job");
  CHECK(calls.load() == 0);
}

TEST_CASE("POST /print returns 503 when scheduler callback is unset",
          "[HttpServer][schedule]") {
  TempDir       dir;
  RunningServer srv(dir.pathString(), nullptr);
  auto          cli = srv.makeClient();

  httplib::UploadFormDataItems items = {
      {form_image_field.data(),
       makePngBytes(expected_image_width, expected_image_height), "image.png",
       "image/png"},
      {form_copies_field.data(), "2", "", ""},
  };

  auto res = cli.Post(print_endpoint.data(), items);
  REQUIRE(res);
  CHECK(res->status == 503);
  auto body = parseJsonResponse(*res);
  CHECK(body["status"] == "error");
  CHECK(body["error"] == "Print scheduler not configured");
  CHECK(body["requested_copies"] == 2);
  CHECK(body["submitted_copies"] == 0);
  CHECK(body["remaining_copies"] == 2);
  CHECK(body["jobs"].is_array());
  CHECK(body["jobs"].empty());
  CHECK(std::filesystem::exists(body["image_path"].get<std::string>()));
}

TEST_CASE(
    "POST /print saves image and print_job JSON and returns 200 on success",
    "[HttpServer][schedule]") {
  TempDir     dir;
  std::string seen_path;
  int         seen_copies = 0;

  RunningServer srv(dir.pathString(),
                    [&](const std::string& image_path, int copies) {
                      seen_path   = image_path;
                      seen_copies = copies;
                      PrintScheduler::ScheduleResult sched;
                      sched.requested_copies = copies;
                      sched.submitted_copies = copies;
                      sched.assignments      = {{1, 2, 101}, {2, 1, 102}};
                      return sched;
                    });
  auto          cli = srv.makeClient();

  const std::string png_bytes =
      makePngBytes(expected_image_width, expected_image_height);
  httplib::UploadFormDataItems items = {
      {form_image_field.data(), png_bytes, "photo.png", "image/png"},
      {form_copies_field.data(), "3", "", ""},
  };

  auto res = cli.Post(print_endpoint.data(), items);
  REQUIRE(res);
  CHECK(res->status == 200);

  auto body = parseJsonResponse(*res);
  CHECK(body["status"] == "ok");
  CHECK_FALSE(body.contains("error"));
  CHECK(body["image_path"] == seen_path);
  CHECK(seen_copies == 3);
  CHECK(body["requested_copies"] == 3);
  CHECK(body["submitted_copies"] == 3);
  CHECK(body["remaining_copies"] == 0);

  REQUIRE(body["jobs"].size() == 2);
  CHECK(body["jobs"][0]["queue"] == "print-queue-1");
  CHECK(body["jobs"][0]["queue_number"] == 1);
  CHECK(body["jobs"][0]["copies"] == 2);
  CHECK(body["jobs"][0]["job_id"] == 101);
  CHECK(body["jobs"][1]["queue"] == "print-queue-2");
  CHECK(body["jobs"][1]["queue_number"] == 2);
  CHECK(body["jobs"][1]["copies"] == 1);
  CHECK(body["jobs"][1]["job_id"] == 102);

  // Verify saved image.png and print_job JSON on disk.
  std::filesystem::path saved_image(body["image_path"].get<std::string>());
  REQUIRE(std::filesystem::exists(saved_image));
  CHECK(readFileBytes(saved_image) == png_bytes);

  std::filesystem::path config_path =
      saved_image.parent_path() / std::string(print_config_filename);
  REQUIRE(std::filesystem::exists(config_path));
  auto job_json = nlohmann::json::parse(readFileBytes(config_path));
  CHECK(job_json["copies"] == 3);
  CHECK(job_json["name"] == "");
}

TEST_CASE("POST /print returns 503 with recovery metadata on schedule failure",
          "[HttpServer][schedule]") {
  TempDir dir;

  SECTION("all copies failed") {
    RunningServer srv(dir.pathString(), [](const std::string&, int copies) {
      PrintScheduler::ScheduleResult sched;
      sched.requested_copies = copies;
      sched.unplaced_copies  = copies;
      sched.error            = "No printers online";
      return sched;
    });
    auto          cli = srv.makeClient();

    httplib::UploadFormDataItems items = {
        {form_image_field.data(),
         makePngBytes(expected_image_width, expected_image_height), "image.png",
         "image/png"},
        {form_copies_field.data(), "4", "", ""},
    };
    auto res = cli.Post(print_endpoint.data(), items);
    REQUIRE(res);
    CHECK(res->status == 503);

    auto body = parseJsonResponse(*res);
    CHECK(body["status"] == "error");
    CHECK(body["error"] == "No printers online");
    CHECK(body["requested_copies"] == 4);
    CHECK(body["submitted_copies"] == 0);
    CHECK(body["remaining_copies"] == 4);
    CHECK(body["jobs"].empty());
    CHECK(std::filesystem::exists(body["image_path"].get<std::string>()));
  }

  SECTION("partial scheduling failure") {
    RunningServer srv(dir.pathString(), [](const std::string&, int copies) {
      PrintScheduler::ScheduleResult sched;
      sched.requested_copies = copies;
      sched.submitted_copies = 2;
      sched.unplaced_copies  = 2;
      sched.assignments      = {{1, 2, 205}};
      sched.error = "Partial failure: some copies could not be scheduled";
      return sched;
    });
    auto          cli = srv.makeClient();

    httplib::UploadFormDataItems items = {
        {form_image_field.data(),
         makePngBytes(expected_image_width, expected_image_height), "image.png",
         "image/png"},
        {form_copies_field.data(), "4", "", ""},
    };
    auto res = cli.Post(print_endpoint.data(), items);
    REQUIRE(res);
    CHECK(res->status == 503);

    auto body = parseJsonResponse(*res);
    CHECK(body["status"] == "error");
    CHECK(body["error"] ==
          "Partial failure: some copies could not be scheduled");
    CHECK(body["requested_copies"] == 4);
    CHECK(body["submitted_copies"] == 2);
    CHECK(body["remaining_copies"] == 2);
    REQUIRE(body["jobs"].size() == 1);
    CHECK(body["jobs"][0]["job_id"] == 205);
    CHECK(std::filesystem::exists(body["image_path"].get<std::string>()));
  }
}

TEST_CASE("POST /print saves optional name field in print_job JSON",
          "[HttpServer][schedule]") {
  TempDir dir;

  RunningServer srv(dir.pathString(), [](const std::string&, int copies) {
    PrintScheduler::ScheduleResult sched;
    sched.requested_copies = copies;
    sched.submitted_copies = copies;
    sched.assignments      = {{1, 1, 101}, {2, 1, 102}};
    return sched;
  });
  auto          cli = srv.makeClient();

  httplib::UploadFormDataItems items = {
      {form_image_field.data(),
       makePngBytes(expected_image_width, expected_image_height), "photo.png",
       "image/png"},
      {form_copies_field.data(), "2", "", ""},
      {form_name_field.data(), "Alice & Bob", "", ""},
  };

  auto res = cli.Post(print_endpoint.data(), items);
  REQUIRE(res);
  CHECK(res->status == 200);

  auto body = parseJsonResponse(*res);
  CHECK(body["status"] == "ok");

  std::filesystem::path saved_image(body["image_path"].get<std::string>());
  std::filesystem::path config_path =
      saved_image.parent_path() / std::string(print_config_filename);
  REQUIRE(std::filesystem::exists(config_path));
  auto job_json = nlohmann::json::parse(readFileBytes(config_path));
  CHECK(job_json["copies"] == 2);
  CHECK(job_json["name"] == "Alice & Bob");
}
