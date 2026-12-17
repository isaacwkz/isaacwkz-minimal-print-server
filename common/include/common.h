#pragma once

#include <cstddef>
#include <string_view>

/* Server constants */
constexpr std::string_view print_endpoint  = "/print";
constexpr std::string_view status_endpoint = "/status";
constexpr int              default_port    = 8080;

/* Glue */
constexpr std::string_view dev_file_storage_path  = "/mnt/sdcard/dev-tmp";
constexpr std::string_view prod_file_storage_path = "/mnt/sdcard/print-store";
constexpr std::string_view form_image_field       = "file";
constexpr std::string_view form_copies_field      = "copies";
constexpr std::string_view form_name_field        = "name";

/* Image constants */
constexpr int              expected_image_width   = 1200;
constexpr int              expected_image_height  = 1800;
constexpr size_t           max_image_upload_bytes = 5 * 1024 * 1024;  // 5 MB
constexpr std::string_view image_filename         = "image.png";
constexpr std::string_view print_config_filename  = "print_job";

/* CUPS constants */
constexpr std::string_view printer_driver =
    "gutenprint.5.3://canon-cp1500/expert";
constexpr std::string_view printer_queue_name   = "print-queue-";
constexpr int              cups_timeout_seconds = 15;
