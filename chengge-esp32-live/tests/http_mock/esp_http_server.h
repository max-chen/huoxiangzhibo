#pragma once
#include <cstddef>
#include <map>
#include <string>
using esp_err_t = int;
struct httpd_req_t {
  std::string status = "200 OK", type, body;
  std::map<std::string, std::string> headers;
};
inline esp_err_t httpd_resp_set_hdr(httpd_req_t *r, const char *k, const char *v) {
  r->headers[k] = v; return 0;
}
inline esp_err_t httpd_resp_set_status(httpd_req_t *r, const char *s) { r->status=s; return 0; }
inline esp_err_t httpd_resp_set_type(httpd_req_t *r, const char *s) { r->type=s; return 0; }
inline esp_err_t httpd_resp_sendstr(httpd_req_t *r, const char *s) { r->body=s; return 0; }
inline esp_err_t httpd_resp_send(httpd_req_t *r, const char *s, size_t n) {
  r->body.assign(s,n); return 0;
}
