#pragma once

int  submit_print_job(const std::string& queue_name,
                      const std::string& jpeg_path, const std::string& job_name,
                      int copies = 1);
void get_printer_list(void);
bool addPrinterToCups(const std::string& queueName,
                      const std::string& deviceUri,
                      const std::string& ppdModel);
void list_printer_queue(void);