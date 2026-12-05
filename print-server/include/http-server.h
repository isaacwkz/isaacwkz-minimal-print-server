#pragma once

void server_register_routes(void);
void server_run(int port);
void server_stop(void);
void server_set_filepath(const std::string& filepath);