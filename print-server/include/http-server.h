#pragma once

#include <functional>
#include <memory>
#include <string>

#include "print-scheduler.h"

namespace httplib {
class Server;
struct Request;
struct Response;
}  // namespace httplib

class HttpServer {
 public:
  using PrintCallback = std::function<PrintScheduler::ScheduleResult(
      const std::string& image_path, int copies)>;
  using StatusCallback = std::function<PrintScheduler::StatusResult()>;

  explicit HttpServer(std::string file_path, PrintCallback on_print,
                      StatusCallback on_status = {});
  ~HttpServer();

  HttpServer(const HttpServer&)            = delete;
  HttpServer& operator=(const HttpServer&) = delete;

  bool run(int port);
  int  bindToAnyPort(const std::string& host = "127.0.0.1");
  bool listenAfterBind();
  void waitUntilReady() const;
  void stop();

 private:
  void configureServer();
  void registerRoutes();
  bool saveUploadedFile(const std::string& print_id,
                        const std::string& image_data, int copies,
                        const std::string& name,
                        std::string&       out_image_path) const;
  void handleStatusRequest(const httplib::Request& req,
                           httplib::Response&      res) const;
  void handlePrintRequest(const httplib::Request& req,
                          httplib::Response&      res) const;

  std::unique_ptr<httplib::Server> svr_;
  std::string                      file_path_;
  PrintCallback                    on_print_;
  StatusCallback                   on_status_;
};
