#include "dashboard_http.h"
#include <cassert>
#include <iostream>
int main() {
  httpd_req_t r;
  const std::string page = "<meta charset=\"utf-8\">火象配置页";
  assert(utf8_page(&r, page.data(), page.size()) == 0);
  assert(r.status == "200 OK" && r.type == "text/html; charset=utf-8" && r.body == page);
  for (const char *status : {"400 Bad Request", "403 Forbidden", "404 Not Found", "500 Internal Server Error"}) {
    r = {};
    assert(utf8_error(&r, status, "中文错误：请连接设备热点") == 0);
    assert(r.status == status && r.type == "text/plain; charset=utf-8");
    assert(r.body == "中文错误：请连接设备热点");
    assert(r.headers.at("Cache-Control") == "no-store");
    assert(r.headers.at("X-Content-Type-Options") == "nosniff");
    assert(r.headers.at("X-Frame-Options") == "DENY");
    assert(r.headers.at("Content-Security-Policy").find("frame-ancestors 'none'") != std::string::npos);
  }
  std::cout << "PASS dashboard HTTP helpers: UTF-8 success/errors, status codes, exact body and security headers\n";
}
