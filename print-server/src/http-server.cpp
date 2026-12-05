
#include <httplib.h>

#include <filesystem>
#include <fstream>

#include "common.h"
#include "image-handler.h"

static httplib::Server svr;
static int             port = default_port;  // Default port
static std::string     file_path;            // Path to save uploaded files

bool save_uploaded_file(const std::string& print_id,
                        const std::string& image_data, const int copies) {
  auto save_path = file_path + "/" + print_id;

  if (!std::filesystem::create_directories(save_path)) {
    std::cerr << "Failed to create directory: " << save_path << std::endl;
    return false;
  }
  std::ofstream outImageFile(save_path + "/" + image_filename.data(),
                             std::ios::binary);
  if (outImageFile.is_open()) {
    outImageFile.write(image_data.data(), image_data.size());
  } else {
    std::cerr << "Failed to open file for writing: "
              << save_path + "/" + image_filename.data() << std::endl;
    return false;
  }
  std::ofstream outPrintJobFile(save_path + "/" + print_config_filename.data(),
                                std::ios::binary);
  if (outPrintJobFile.is_open()) {
    outPrintJobFile << copies;
  } else {
    std::cerr << "Failed to open file for writing: "
              << save_path + "/" + print_config_filename.data() << std::endl;
    return false;
  }
  return true;
}

void handle_print_request(const httplib::Request& req, httplib::Response& res) {
  bool is_valid = false;
  auto file     = req.form.get_file(form_image_field.data());
  auto filesize = file.content.size();
  int  copies   = 0;

  if (filesize == 0) {
    res.status = 400;
    res.set_content("No file uploaded\n", "text/plain");
    return;
  }

  if (!check_image_dimensions(file.content.data(), filesize, &is_valid)) {
    res.status = 400;
    res.set_content("Unable to parse image\n", "text/plain");
    return;
  }

  if (!is_valid) {
    res.status = 400;
    res.set_content("Invalid image dimensions\n", "text/plain");
    return;
  }

  try {
    copies = std::stoi(req.form.get_field(form_copies_field.data()));
  } catch (const std::invalid_argument& e) {
    res.status = 400;
    res.set_content("Invalid number of copies\n", "text/plain");
    return;
  }

  if (!save_uploaded_file(
          std::to_string(req.start_time_.time_since_epoch().count()),
          file.content, copies)) {
    res.status = 500;
    res.set_content("Failed to save print job\n", "text/plain");
  }

  std::cout << "Received print request with file: " << file.filename
            << ", size: " << filesize << " bytes" << std::endl
            << "Number of copies: " << copies << std::endl;

  res.set_content("Print request received\n", "text/plain");
}

void server_register_routes(void) {
  svr.Get("/hi", [](const httplib::Request& /*req*/, httplib::Response& res) {
    res.set_content("Hello World!\n", "text/plain");
  });

  svr.Post(print_endpoint.data(), handle_print_request);
}

void server_run(int port) {
  std::cout << "Starting server on port " << port << "..." << std::endl;
  svr.listen("0.0.0.0", port);

  std::cout << "Server stopped " << std::endl;
}

void server_stop(void) { svr.stop(); }

void server_set_filepath(const std::string& filepath) { file_path = filepath; }