#include <iostream>

#include <httplib.h>

int main() {
	std::cout << "Hello, World!" << std::endl;

	httplib::Server svr;

	svr.Get("/hi", [](const httplib::Request & /*req*/, httplib::Response &res) {
		res.set_content("Hello World!", "text/plain");
	});

	svr.listen("0.0.0.0", 8080);

	return 0;
}